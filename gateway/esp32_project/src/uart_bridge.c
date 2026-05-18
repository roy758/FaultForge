#include "uart_bridge.h"
#include "mqtt_bridge.h"
#include "link_monitor.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"

#include <string.h>
#include <stdio.h>

#define TAG            "uart_bridge"
#define UART_PORT      UART_NUM_1
#define UART_BAUD      115200
#define UART_TX_PIN    17
#define UART_RX_PIN    18
#define UART_BUF_SIZE  1024

/* TX 队列：持有完整帧（最大帧长度字节）*/
#define TX_QUEUE_DEPTH  8
#define TX_ITEM_SIZE    PROTO_MAX_FRAME_LEN

static QueueHandle_t     s_tx_queue;
static StaticQueue_t     s_tx_queue_buf;
static uint8_t           s_tx_queue_storage[TX_QUEUE_DEPTH * TX_ITEM_SIZE];

static SemaphoreHandle_t s_tx_mutex;
static StaticSemaphore_t s_tx_mutex_buf;

static uart_bridge_stats_t s_stats;

/* ── 初始化 ─────────────────────────────────────────────────── */
void uart_bridge_init(void)
{
    uart_config_t cfg = {
        .baud_rate  = UART_BAUD,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
    };
    uart_driver_install(UART_PORT, UART_BUF_SIZE * 2, 0, 0, NULL, 0);
    uart_param_config(UART_PORT, &cfg);
    uart_set_pin(UART_PORT, UART_TX_PIN, UART_RX_PIN,
                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);

    s_tx_queue = xQueueCreateStatic(TX_QUEUE_DEPTH, TX_ITEM_SIZE,
                                    s_tx_queue_storage, &s_tx_queue_buf);
    s_tx_mutex = xSemaphoreCreateMutexStatic(&s_tx_mutex_buf);

    memset(&s_stats, 0, sizeof(s_stats));
}

/* ── 向 STM32 发送（入 TX 队列，不阻塞，满则丢最旧）──────── */
int uart_bridge_send(proto_frame_type_t type,
                     const uint8_t *data, uint8_t len)
{
    uint8_t  frame_buf[PROTO_MAX_FRAME_LEN];
    uint16_t frame_len = 0;

    if (proto_build(type, data, len, frame_buf, &frame_len) != 0)
        return -1;

    /* 队列满时丢最旧帧，保证实时性 */
    if (xQueueSend(s_tx_queue, frame_buf, 0) == errQUEUE_FULL) {
        uint8_t discard[TX_ITEM_SIZE];
        xQueueReceive(s_tx_queue, discard, 0);
        xQueueSend(s_tx_queue, frame_buf, 0);
        ESP_LOGW(TAG, "TX queue full, discarded oldest frame");
    }
    return 0;
}

/* ── RX 任务：接收 → 状态机解析 → 分发 ────────────────────── */
void uart_rx_task(void *arg)
{
    (void)arg;
    proto_parser_t parser;
    proto_parser_init(&parser);

    uint8_t buf[256];

    for (;;)
    {
        int len = uart_read_bytes(UART_PORT, buf, sizeof(buf),
                                  pdMS_TO_TICKS(20));
        if (len <= 0) continue;

        for (int i = 0; i < len; i++)
        {
            proto_frame_t frame;
            if (!proto_parser_feed(&parser, buf[i], &frame)) continue;

            s_stats.rx_frames++;
            link_monitor_update_stm32();  /* 收到任何合法帧即更新链路 */

            switch (frame.type)
            {
            case FRAME_HEARTBEAT:
            {
                /* 回复 ACK */
                proto_heartbeat_payload_t *hb =
                    (proto_heartbeat_payload_t *)frame.data;
                proto_ack_payload_t ack = {
                    .acked_type = FRAME_HEARTBEAT,
                    .acked_seq  = hb->seq,
                    .status     = 0,
                };
                uart_bridge_send(FRAME_ACK,
                                 (const uint8_t *)&ack, sizeof(ack));

                ESP_LOGI(TAG, "HB from STM32 seq=%lu uptime=%lu",
                         (unsigned long)hb->seq,
                         (unsigned long)hb->uptime_s);
                break;
            }

            case FRAME_DATA_UP:
                /* 直接透传 STM32 的 JSON payload，不额外包装 */
                mqtt_bridge_publish((const uint8_t *)frame.data,
                                   (uint16_t)frame.data_len);
                break;

            case FRAME_STATUS_RSP:
                ESP_LOGI(TAG, "STATUS_RSP from STM32 len=%d", frame.data_len);
                break;

            case FRAME_ACK:
                ESP_LOGD(TAG, "ACK from STM32");
                break;

            default:
                break;
            }
        }
    }
}

/* ── TX 任务：从队列取帧 → UART 发送 ───────────────────────── */
void uart_tx_task(void *arg)
{
    (void)arg;
    uint8_t frame_buf[TX_ITEM_SIZE];

    for (;;)
    {
        if (xQueueReceive(s_tx_queue, frame_buf, portMAX_DELAY) != pdTRUE)
            continue;

        /* 前 4 字节是帧头+类型+长度，实际帧长 = 6 + data_len */
        uint16_t frame_len = (uint16_t)(PROTO_OVERHEAD + frame_buf[3]);
        uart_write_bytes(UART_PORT, (const char *)frame_buf, frame_len);
        s_stats.tx_frames++;
        ESP_LOGI(TAG, "TX type=0x%02X len=%d", frame_buf[2], frame_len);
    }
}

void uart_bridge_get_stats(uart_bridge_stats_t *out)
{
    if (out) *out = s_stats;
}
