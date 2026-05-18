#include "uart_driver.h"
#include "usart.h"
#include "FreeRTOS.h"
#include "semphr.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

/* hdma_usart1_rx 声明在 usart.c，usart.h 未导出，直接 extern */
extern DMA_HandleTypeDef hdma_usart1_rx;

/* ── DMA 循环缓冲 (USART1 RX) ───────────────────────────────── */
#define DMA_BUF_SIZE 256U
#define RING_BUF_SIZE 512U

static uint8_t s_dma_buf[DMA_BUF_SIZE];

static uint8_t s_ring_buf[RING_BUF_SIZE];
static volatile uint16_t s_ring_head; /* ISR 写 */
static volatile uint16_t s_ring_tail; /* task 读 */
static volatile uint16_t s_dma_last;  /* 上次处理到的 DMA 位置 */

static SemaphoreHandle_t s_rx_sem;    /* IDLE 触发，通知 RX task */
static SemaphoreHandle_t s_tx_mutex;  /* 保护 USART1 TX */
static SemaphoreHandle_t s_dbg_mutex; /* 保护 USART2 TX */

/* ── 初始化 ─────────────────────────────────────────────────── */
void uart_driver_init(void)
{
    s_ring_head = 0;
    s_ring_tail = 0;
    s_dma_last = 0;

    s_rx_sem = xSemaphoreCreateBinary();
    s_tx_mutex = xSemaphoreCreateMutex();
    s_dbg_mutex = xSemaphoreCreateMutex();

    /* 启动循环 DMA 接收（DMA_CIRCULAR 已在 usart.c MspInit 里设置） */
    HAL_UART_Receive_DMA(&huart1, s_dma_buf, DMA_BUF_SIZE);
    /* 使能 IDLE 中断（帧尾检测） */
    __HAL_UART_ENABLE_IT(&huart1, UART_IT_IDLE);
}

/* ── IDLE 中断处理（从 USART1_IRQHandler 调用）──────────────── */
void uart_idle_isr_esp(void)
{
    /* 当前 DMA 写入位置 = BUF_SIZE - NDTR */
    uint16_t cur = (uint16_t)(DMA_BUF_SIZE -
                              __HAL_DMA_GET_COUNTER(&hdma_usart1_rx));

    /* 把新字节从 DMA 缓冲搬到环形缓冲 */
    while (s_dma_last != cur)
    {
        uint16_t next = (uint16_t)((s_ring_head + 1U) % RING_BUF_SIZE);
        if (next != s_ring_tail)
        { /* 缓冲未满才写入 */
            s_ring_buf[s_ring_head] = s_dma_buf[s_dma_last];
            s_ring_head = next;
        }
        s_dma_last = (uint16_t)((s_dma_last + 1U) % DMA_BUF_SIZE);
    }

    /* 通知等待中的 RX task */
    BaseType_t woke = pdFALSE;
    xSemaphoreGiveFromISR(s_rx_sem, &woke);
    portYIELD_FROM_ISR(woke);
}

/* DMA 半满/全满时也同步一次（防止快速发送方撑满缓冲） */
void HAL_UART_RxHalfCpltCallback(UART_HandleTypeDef *h)
{
    if (h->Instance == USART1)
        uart_idle_isr_esp();
}

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *h)
{
    if (h->Instance == USART1)
        uart_idle_isr_esp();
}

/* ORE/FE/NE 错误会让 HAL 停掉 DMA 接收，在此重启 */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *h)
{
    if (h->Instance == USART1)
    {
        __HAL_UART_CLEAR_OREFLAG(&huart1);
        HAL_UART_Receive_DMA(&huart1, s_dma_buf, DMA_BUF_SIZE);
        __HAL_UART_ENABLE_IT(&huart1, UART_IT_IDLE);
    }
}

/* ── 公开接口 ───────────────────────────────────────────────── */
void *uart_get_rx_sem(void) { return (void *)s_rx_sem; }

/* 从环形缓冲读取（task 上下文，单消费者）*/
uint16_t uart_esp_read(uint8_t *buf, uint16_t max_len)
{
    uint16_t count = 0;
    while (count < max_len && s_ring_tail != s_ring_head)
    {
        buf[count++] = s_ring_buf[s_ring_tail];
        s_ring_tail = (uint16_t)((s_ring_tail + 1U) % RING_BUF_SIZE);
    }
    return count;
}

/* 向 ESP32 发送（USART1 阻塞 TX，mutex 保护）*/
int uart_esp_send(const uint8_t *data, uint16_t len)
{
    if (s_tx_mutex == NULL)
    {
        /* 调度器启动前的简易路径 */
        return (HAL_UART_Transmit(&huart1, (uint8_t *)data, len, 200) == HAL_OK)
                   ? 0
                   : -1;
    }
    if (xSemaphoreTake(s_tx_mutex, pdMS_TO_TICKS(200)) != pdTRUE)
        return -2;
    HAL_StatusTypeDef r = HAL_UART_Transmit(&huart1, (uint8_t *)data, len, 200);
    xSemaphoreGive(s_tx_mutex);
    return (r == HAL_OK) ? 0 : -3;
}

/* USART2 调试输出（阻塞 TX，mutex 保护）*/
void uart_debug_printf(const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0)
        return;

    if (s_dbg_mutex == NULL)
    {
        /* 调度器启动前直接发 */
        HAL_UART_Transmit(&huart2, (uint8_t *)buf, (uint16_t)n, 200);
        return;
    }

    /* 始终尝试获取 mutex，即使失败也直接发送（不阻塞日志输出）*/
    BaseType_t took = xSemaphoreTake(s_dbg_mutex, pdMS_TO_TICKS(100));
    HAL_UART_Transmit(&huart2, (uint8_t *)buf, (uint16_t)n, 200);
    if (took == pdTRUE)
    {
        xSemaphoreGive(s_dbg_mutex);
    }
}
