#ifndef UART_BRIDGE_H
#define UART_BRIDGE_H

#include "protocol.h"
#include <stdint.h>

/* ── 初始化（在 app_main 中调用，WiFi/MQTT 之前）───────────── */
void uart_bridge_init(void);

/* ── 向 STM32 发送一帧（线程安全）─────────────────────────── */
int uart_bridge_send(proto_frame_type_t type,
                     const uint8_t *data, uint8_t len);

/* ── FreeRTOS 任务入口（在 app_main xTaskCreate 中注册）─────── */
void uart_rx_task(void *arg);   /* 优先级 5：接收 + 解析 + 分发 */
void uart_tx_task(void *arg);   /* 优先级 4：从队列取帧发送      */

/* ── 统计 ────────────────────────────────────────────────────── */
typedef struct {
    uint32_t rx_frames;
    uint32_t tx_frames;
    uint32_t crc_errors;
    uint32_t timeouts;
} uart_bridge_stats_t;

void uart_bridge_get_stats(uart_bridge_stats_t *out);

#endif /* UART_BRIDGE_H */
