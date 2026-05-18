#include "comm_manager.h"
#include "uart_driver.h"
#include "protocol.h"
#include "test_data_gen.h"
#include "stm32f4xx_hal.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include <string.h>

#define FRAME_QUEUE_DEPTH 8U
#define HEARTBEAT_MS 1000U
#define LINK_TIMEOUT_MS 5000U

static QueueHandle_t s_frame_q;
static volatile bool s_link_online = false;
static volatile uint32_t s_last_ack_tick = 0;
static volatile uint32_t s_hb_seq = 0;

void comm_manager_init(void)
{
    s_frame_q = xQueueCreate(FRAME_QUEUE_DEPTH, sizeof(proto_frame_t));
}

/* ── uart_rx_task ────────────────────────────────────────────
 * 从环形缓冲逐字节喂给协议解析器，帧完整后入队
 */
static void uart_rx_task(void *arg)
{
    (void)arg;
    proto_parser_t parser;
    proto_parser_init(&parser);
    proto_frame_t frame;

    for (;;)
    {
        /* 等待 IDLE 中断通知，最多 50ms 超时（兜底轮询）*/
        xSemaphoreTake((SemaphoreHandle_t)uart_get_rx_sem(), pdMS_TO_TICKS(50));

        uint8_t buf[64];
        uint16_t n = uart_esp_read(buf, sizeof(buf));
        for (uint16_t i = 0; i < n; i++)
        {
            if (proto_parser_feed(&parser, buf[i], &frame))
            {
                /* 队满时丢弃最旧一帧，保持实时性 */
                if (xQueueSend(s_frame_q, &frame, 0) != pdTRUE)
                {
                    proto_frame_t discard;
                    xQueueReceive(s_frame_q, &discard, 0);
                    xQueueSend(s_frame_q, &frame, 0);
                }
            }
        }
    }
}

/* ── comm_proto_task ─────────────────────────────────────────
 * 处理帧、发送心跳、监测链路状态
 */
static void comm_proto_task(void *arg)
{
    (void)arg;
    uint32_t last_hb = 0;
    proto_frame_t frame;
    uint8_t out[PROTO_MAX_FRAME_LEN];
    uint16_t out_len;

    uart_debug_printf("\r\n=== STM32 comm_proto started ===\r\n");
    uart_debug_printf("USART1 115200 8N1 → ESP32\r\n\r\n");

    for (;;)
    {
        /* 处理收到的帧（最多等 100ms）*/
        if (xQueueReceive(s_frame_q, &frame, pdMS_TO_TICKS(100)) == pdTRUE)
        {
            switch (frame.type)
            {

            case FRAME_HEARTBEAT:
                /* 回 ACK */
                proto_build(FRAME_ACK, NULL, 0, out, &out_len);
                uart_esp_send(out, out_len);
                s_last_ack_tick = HAL_GetTick();
                if (!s_link_online)
                {
                    s_link_online = true;
                    uart_debug_printf("[COMM] ESP32 ONLINE\r\n");
                }
                break;

            case FRAME_ACK:
                s_last_ack_tick = HAL_GetTick();
                if (!s_link_online)
                {
                    s_link_online = true;
                    uart_debug_printf("[COMM] ESP32 ONLINE (ACK)\r\n");
                }
                break;

            case FRAME_CMD_DOWN:
                if (frame.data_len > 0U)
                {
                    frame.data[frame.data_len] = '\0';
                    uart_debug_printf("[CMD]  %s\r\n", (char *)frame.data);
                    if (frame.data_len >= 6 && strncmp((char *)frame.data, "get it", 6) == 0)
                    {
                        test_data_gen_set_mode(TEST_MODE_SINE);
                        uart_debug_printf("[MODE] → SINE mode\r\n");
                    }
                    else if (frame.data_len >= 5 && strncmp((char *)frame.data, "hello", 5) == 0)
                    {
                        test_data_gen_set_mode(TEST_MODE_HELLO);
                        uart_debug_printf("[MODE] → HELLO mode\r\n");
                    }
                }
                break;

            default:
                break;
            }
        }

        uint32_t now = HAL_GetTick();

        /* 每秒发一次心跳 */
        if (now - last_hb >= HEARTBEAT_MS)
        {
            last_hb = now;
            proto_heartbeat_payload_t hb = {
                .device_id = 0x02, /* STM32 = 0x02 */
                .seq = s_hb_seq++,
                .uptime_s = now / 1000U,
            };
            proto_build(FRAME_HEARTBEAT, (const uint8_t *)&hb,
                        (uint8_t)sizeof(hb), out, &out_len);
            uart_esp_send(out, out_len);
        }

        /* 链路超时检测 */
        if (s_link_online && (now - s_last_ack_tick >= LINK_TIMEOUT_MS))
        {
            s_link_online = false;
            uart_debug_printf("[COMM] ESP32 OFFLINE (timeout %ums)\r\n",
                              (unsigned)(LINK_TIMEOUT_MS));
        }
    }
}

void comm_manager_create_tasks(void)
{
    xTaskCreate(uart_rx_task, "uart_rx", 256, NULL, 5, NULL);
    xTaskCreate(comm_proto_task, "comm_proto", 384, NULL, 3, NULL);
}

int comm_send_data(const uint8_t *data, uint8_t len)
{
    uint8_t out[PROTO_MAX_FRAME_LEN];
    uint16_t out_len;
    if (proto_build(FRAME_DATA_UP, data, len, out, &out_len) != 0)
        return -1;
    return uart_esp_send(out, out_len);
}

bool comm_is_link_online(void) { return s_link_online; }
