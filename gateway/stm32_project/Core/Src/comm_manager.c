#include "comm_manager.h"
#include "test_data_gen.h"
#include "uart_driver.h"
#include "main.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include <stdio.h>
#include <string.h>

#define HEARTBEAT_SEND_MS  1000U
#define ESP_TIMEOUT_MS     5000U
#define DEVICE_ID_STM32    0x02U
#define PROTO_QUEUE_DEPTH  8

static proto_parser_t  s_esp_parser;
static proto_parser_t  s_dbg_parser;

static volatile link_state_t s_link_state    = LINK_OFFLINE;
static volatile uint32_t     s_last_hb_tick  = 0;
static volatile uint32_t     s_hb_seq        = 0;

/* ── 帧队列（uart task → protocol task）────────────────────── */
static StaticQueue_t s_queue_cb;
static uint8_t       s_queue_storage[PROTO_QUEUE_DEPTH * sizeof(proto_frame_t)];
static QueueHandle_t s_frame_queue;

/* ── 协议任务静态内存 ───────────────────────────────────────── */
static StaticTask_t s_proto_tcb;
static StackType_t  s_proto_stack[1024];

/* ── 调试口打印 ──────────────────────────────────────────────── */
static void dbg_tx(const char *s)
{
    uart_send(UART_CH_DEBUG, (const uint8_t *)s, (uint16_t)strlen(s));
}

static void debug_print_tx(const uint8_t *buf, uint16_t len)
{
    char line[8];
    dbg_tx("[TX->ESP] ");
    for (uint16_t i = 0; i < len; i++) {
        snprintf(line, sizeof(line), "%02X ", buf[i]);
        uart_send(UART_CH_DEBUG, (const uint8_t *)line, 3);
    }
    dbg_tx("\r\n");
}

static void debug_print_rx(const proto_frame_t *f)
{
    char line[64];
    snprintf(line, sizeof(line), "[RX<-ESP] type=0x%02X len=%d\r\n",
             (unsigned)f->type, f->data_len);
    dbg_tx(line);
}

/* ── 发送应答帧 ──────────────────────────────────────────────── */
static void send_ack(proto_frame_type_t acked_type, uint32_t acked_seq)
{
    proto_ack_payload_t ack = { .acked_type = (uint8_t)acked_type,
                                .acked_seq  = acked_seq, .status = 0 };
    uint8_t  fb[PROTO_MAX_FRAME_LEN]; uint16_t fl = 0;
    proto_build(FRAME_ACK, (const uint8_t *)&ack, sizeof(ack), fb, &fl);
    uart_send(UART_CH_ESP, fb, fl);
    debug_print_tx(fb, fl);
}

/* ── 处理来自 ESP32 的完整帧 ────────────────────────────────── */
static void handle_esp_frame(const proto_frame_t *f)
{
    debug_print_rx(f);
    switch (f->type) {
    case FRAME_HEARTBEAT: {
        s_last_hb_tick = HAL_GetTick();
        s_link_state   = LINK_ONLINE;
        proto_heartbeat_payload_t *hb = (proto_heartbeat_payload_t *)f->data;
        send_ack(FRAME_HEARTBEAT, hb->seq);
        char msg[64];
        snprintf(msg, sizeof(msg), "[HB] ESP32 seq=%lu\r\n", (unsigned long)hb->seq);
        dbg_tx(msg);
        break;
    }
    case FRAME_CMD_DOWN: {
        /* 把数据复制为 C 字符串方便匹配 */
        char cmd_buf[64];
        uint8_t clen = (f->data_len < (uint8_t)(sizeof(cmd_buf) - 1))
                       ? f->data_len : (uint8_t)(sizeof(cmd_buf) - 1);
        memcpy(cmd_buf, f->data, clen);
        cmd_buf[clen] = '\0';

        char msg[96];
        snprintf(msg, sizeof(msg), "[CMD] len=%d data=%s\r\n", f->data_len, cmd_buf);
        dbg_tx(msg);

        if (strstr(cmd_buf, "get it") != NULL) {
            dbg_tx("[CMD] GOT 'get it' -> SINE WAVE mode\r\n");
            test_data_gen_set_mode(TEST_MODE_SINE);
        }
        break;
    }
    case FRAME_STATUS_REQ: {
        uint8_t rsp[8];
        uint32_t uptime = HAL_GetTick() / 1000UL;
        memcpy(rsp, &uptime, 4);
        memcpy(rsp + 4, (void *)&s_hb_seq, 4);
        comm_send_to_esp(FRAME_STATUS_RSP, rsp, sizeof(rsp));
        break;
    }
    default: break;
    }
}

/* ── 初始化 ─────────────────────────────────────────────────── */
void comm_manager_init(void)
{
    proto_parser_init(&s_esp_parser);
    proto_parser_init(&s_dbg_parser);
    s_frame_queue = xQueueCreateStatic(PROTO_QUEUE_DEPTH,
                                       sizeof(proto_frame_t),
                                       s_queue_storage, &s_queue_cb);
}

void comm_manager_create_tasks(void)
{
    xTaskCreateStatic(comm_protocol_task_entry, "proto", 1024, NULL, 3,
                      s_proto_stack, &s_proto_tcb);
}

/* ── uart_driver 喂入字节 ───────────────────────────────────── */
void comm_esp_rx_feed(const uint8_t *data, uint16_t len)
{
    proto_frame_t frame;
    for (uint16_t i = 0; i < len; i++) {
        if (proto_parser_feed(&s_esp_parser, data[i], &frame))
            xQueueSendFromISR(s_frame_queue, &frame, NULL);
    }
}

void comm_debug_rx_feed(const uint8_t *data, uint16_t len)
{
    proto_frame_t frame;
    for (uint16_t i = 0; i < len; i++) {
        if (proto_parser_feed(&s_dbg_parser, data[i], &frame))
            handle_esp_frame(&frame);
    }
}

/* ── 对外发送 ────────────────────────────────────────────────── */
int comm_send_to_esp(proto_frame_type_t type, const uint8_t *data, uint8_t len)
{
    uint8_t fb[PROTO_MAX_FRAME_LEN]; uint16_t fl = 0;
    if (proto_build(type, data, len, fb, &fl) != 0) return -1;
    debug_print_tx(fb, fl);
    return uart_send(UART_CH_ESP, fb, fl);
}

int comm_send_data(const uint8_t *payload, uint8_t len)
{
    return comm_send_to_esp(FRAME_DATA_UP, payload, len);
}

link_state_t comm_get_link_state(void) { return s_link_state; }

/* ── 协议任务主循环 ─────────────────────────────────────────── */
void comm_protocol_task_entry(void *arg)
{
    (void)arg;
    uint32_t     last_hb_send = 0;
    link_state_t prev_state   = LINK_OFFLINE;

    for (;;) {
        proto_frame_t frame;
        if (xQueueReceive(s_frame_queue, &frame, pdMS_TO_TICKS(100)) == pdTRUE)
            handle_esp_frame(&frame);

        uint32_t now = HAL_GetTick();

        /* 定时发送心跳 */
        if ((now - last_hb_send) >= HEARTBEAT_SEND_MS) {
            last_hb_send = now;
            proto_heartbeat_payload_t hb = { .device_id = DEVICE_ID_STM32,
                                              .seq = s_hb_seq++,
                                              .uptime_s = now / 1000UL };
            comm_send_to_esp(FRAME_HEARTBEAT, (const uint8_t *)&hb, sizeof(hb));
        }

        /* 超时检测 */
        if (s_link_state == LINK_ONLINE && (now - s_last_hb_tick) > ESP_TIMEOUT_MS)
            s_link_state = LINK_OFFLINE;

        /* 状态变化输出 */
        if (s_link_state != prev_state) {
            prev_state = s_link_state;
            dbg_tx(s_link_state == LINK_ONLINE
                   ? "[LINK] ESP32 ONLINE\r\n"
                   : "[LINK] ESP32 OFFLINE\r\n");
        }

        /* 离线时 LED 快闪 */
        if (s_link_state == LINK_OFFLINE) {
            HAL_GPIO_TogglePin(LED_GPIO_Port, LED_Pin);
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}
