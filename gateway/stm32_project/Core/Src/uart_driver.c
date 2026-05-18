#include "uart_driver.h"
#include "comm_manager.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include <string.h>

/* ── 无锁环形缓冲（ISR 写，Task 读）────────────────────────── */
typedef struct {
    uint8_t  buf[UART_RING_BUF_SIZE];
    volatile uint16_t head;
    volatile uint16_t tail;
} ring_buf_t;

static uint16_t rb_next(uint16_t i) { return (i + 1U) % UART_RING_BUF_SIZE; }

static void rb_write(ring_buf_t *rb, const uint8_t *data, uint16_t len,
                     uint32_t *overflow)
{
    for (uint16_t i = 0; i < len; i++) {
        uint16_t next = rb_next(rb->head);
        if (next == rb->tail) { (*overflow) += (len - i); break; }
        rb->buf[rb->head] = data[i];
        rb->head = next;
    }
}

static uint16_t rb_read(ring_buf_t *rb, uint8_t *out, uint16_t max)
{
    uint16_t n = 0;
    while (n < max && rb->tail != rb->head) {
        out[n++] = rb->buf[rb->tail];
        rb->tail = rb_next(rb->tail);
    }
    return n;
}

static uint16_t rb_available(const ring_buf_t *rb)
{
    return (rb->head >= rb->tail)
           ? (uint16_t)(rb->head - rb->tail)
           : (uint16_t)(UART_RING_BUF_SIZE - rb->tail + rb->head);
}

/* ── 每通道状态 ─────────────────────────────────────────────── */
typedef struct {
    UART_HandleTypeDef *huart;
    DMA_HandleTypeDef  *hdma_rx;
    DMA_HandleTypeDef  *hdma_tx;
    uint8_t             dma_buf[UART_DMA_BUF_SIZE];
    uint16_t            dma_old_pos;
    ring_buf_t          ring;
    uart_stats_t        stats;
    SemaphoreHandle_t   tx_mutex;
    SemaphoreHandle_t   tx_done;
    TaskHandle_t        task_handle;
    StaticSemaphore_t   tx_mutex_buf;
    StaticSemaphore_t   tx_done_buf;
} uart_ch_t;

static uart_ch_t s_ch[UART_CH_COUNT];

/* ── 初始化 ─────────────────────────────────────────────────── */
void uart_driver_init(UART_HandleTypeDef *h1, UART_HandleTypeDef *h2,
                      DMA_HandleTypeDef *d1rx, DMA_HandleTypeDef *d1tx,
                      DMA_HandleTypeDef *d2rx, DMA_HandleTypeDef *d2tx)
{
    s_ch[UART_CH_ESP].huart   = h1; s_ch[UART_CH_ESP].hdma_rx   = d1rx; s_ch[UART_CH_ESP].hdma_tx   = d1tx;
    s_ch[UART_CH_DEBUG].huart = h2; s_ch[UART_CH_DEBUG].hdma_rx = d2rx; s_ch[UART_CH_DEBUG].hdma_tx = d2tx;

    for (int i = 0; i < UART_CH_COUNT; i++) {
        uart_ch_t *c = &s_ch[i];
        memset(&c->ring, 0, sizeof(c->ring));
        memset(&c->stats, 0, sizeof(c->stats));
        c->dma_old_pos = 0;
        c->task_handle = NULL;
        c->tx_mutex = xSemaphoreCreateMutexStatic(&c->tx_mutex_buf);
        c->tx_done  = xSemaphoreCreateBinaryStatic(&c->tx_done_buf);
        HAL_UART_Receive_DMA(c->huart, c->dma_buf, UART_DMA_BUF_SIZE);
        __HAL_UART_ENABLE_IT(c->huart, UART_IT_IDLE);
    }
}

/* ── 任务静态内存 ───────────────────────────────────────────── */
static StaticTask_t s_esp_tcb;   static StackType_t s_esp_stack[512];
static StaticTask_t s_dbg_tcb;   static StackType_t s_dbg_stack[512];

static void uart_esp_task(void *arg)
{
    (void)arg;
    s_ch[UART_CH_ESP].task_handle = xTaskGetCurrentTaskHandle();
    uint8_t tmp[UART_RING_BUF_SIZE];
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        uint16_t len = uart_read(UART_CH_ESP, tmp, sizeof(tmp));
        if (len > 0) comm_esp_rx_feed(tmp, len);
    }
}

static void uart_debug_task(void *arg)
{
    (void)arg;
    s_ch[UART_CH_DEBUG].task_handle = xTaskGetCurrentTaskHandle();
    uint8_t tmp[UART_RING_BUF_SIZE];
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        uint16_t len = uart_read(UART_CH_DEBUG, tmp, sizeof(tmp));
        if (len > 0) comm_debug_rx_feed(tmp, len);
    }
}

void uart_driver_create_tasks(void)
{
    xTaskCreateStatic(uart_esp_task,   "uartEsp", 512, NULL, 5, s_esp_stack, &s_esp_tcb);
    xTaskCreateStatic(uart_debug_task, "uartDbg", 512, NULL, 4, s_dbg_stack, &s_dbg_tcb);
}

/* ── IDLE 中断（ISR 上下文）────────────────────────────────── */
void uart_idle_isr(uart_channel_t ch)
{
    uart_ch_t *c = &s_ch[ch];
    if (!__HAL_UART_GET_FLAG(c->huart, UART_FLAG_IDLE)) return;
    __HAL_UART_CLEAR_IDLEFLAG(c->huart);

    uint16_t pos  = (uint16_t)UART_DMA_BUF_SIZE - (uint16_t)__HAL_DMA_GET_COUNTER(c->hdma_rx);
    uint16_t old  = c->dma_old_pos;
    uint16_t n;

    if (pos >= old) {
        n = pos - old;
        rb_write(&c->ring, &c->dma_buf[old], n, &c->stats.rx_overflow);
    } else {
        n = UART_DMA_BUF_SIZE - old + pos;
        rb_write(&c->ring, &c->dma_buf[old], UART_DMA_BUF_SIZE - old, &c->stats.rx_overflow);
        rb_write(&c->ring, &c->dma_buf[0],   pos,                      &c->stats.rx_overflow);
    }
    c->dma_old_pos     = pos;
    c->stats.rx_bytes += n;

    if (n > 0 && ch == UART_CH_ESP) {
        /* 诊断：只要 PA10 收到任何字节就在调试口打印 */
        const char *dbg = "[ESP_RX]\r\n";
        HAL_UART_Transmit(s_ch[UART_CH_DEBUG].huart,
                          (uint8_t *)dbg, 9, 5);
    }

    if (c->task_handle) {
        BaseType_t woken = pdFALSE;
        vTaskNotifyGiveFromISR(c->task_handle, &woken);
        portYIELD_FROM_ISR(woken);
    }
}

/* ── HAL TX 完成回调 ────────────────────────────────────────── */
void HAL_UART_TxCpltCallback(UART_HandleTypeDef *huart)
{
    for (int i = 0; i < UART_CH_COUNT; i++) {
        if (s_ch[i].huart == huart) {
            BaseType_t woken = pdFALSE;
            xSemaphoreGiveFromISR(s_ch[i].tx_done, &woken);
            portYIELD_FROM_ISR(woken);
            break;
        }
    }
}

/* ── 发送（多任务安全）──────────────────────────────────────── */
int uart_send(uart_channel_t ch, const uint8_t *data, uint16_t len)
{
    if (ch >= UART_CH_COUNT || !data || len == 0) return -1;
    uart_ch_t *c = &s_ch[ch];
    xSemaphoreTake(c->tx_mutex, portMAX_DELAY);
    HAL_UART_Transmit_DMA(c->huart, (uint8_t *)data, len);
    xSemaphoreTake(c->tx_done, pdMS_TO_TICKS(1000));
    c->stats.tx_bytes += len;
    xSemaphoreGive(c->tx_mutex);
    return 0;
}

uint16_t uart_read(uart_channel_t ch, uint8_t *buf, uint16_t max)
{
    if (ch >= UART_CH_COUNT) return 0;
    return rb_read(&s_ch[ch].ring, buf, max);
}

uint16_t uart_available(uart_channel_t ch)
{
    if (ch >= UART_CH_COUNT) return 0;
    return rb_available(&s_ch[ch].ring);
}

void uart_get_stats(uart_channel_t ch, uart_stats_t *out)
{
    if (ch < UART_CH_COUNT && out) *out = s_ch[ch].stats;
}
