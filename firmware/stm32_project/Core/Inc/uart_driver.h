#ifndef UART_DRIVER_H
#define UART_DRIVER_H

#include <stdint.h>

/* USART1 (PA9/PA10, 115200) → ESP32
 * USART2 (PA2/PA3,  115200) → debug 串口 (TX only)
 *
 * 接收：循环 DMA + UART IDLE 中断 → 软件环形缓冲
 * 发送：HAL 阻塞轮询 TX（帧短，时延可接受）
 */

void     uart_driver_init(void);

int      uart_esp_send(const uint8_t *data, uint16_t len);
uint16_t uart_esp_read(uint8_t *buf, uint16_t max_len);

void     uart_debug_printf(const char *fmt, ...);

/* 在 USART1_IRQHandler 的 USER CODE 中调用 */
void     uart_idle_isr_esp(void);

/* comm_manager 用于等待新数据到来 */
void    *uart_get_rx_sem(void);

#endif /* UART_DRIVER_H */
