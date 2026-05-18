#ifndef UART_DRIVER_H
#define UART_DRIVER_H

#include "main.h"
#include <stdint.h>

#define UART_DMA_BUF_SIZE   512U
#define UART_RING_BUF_SIZE 1024U

typedef enum { UART_CH_ESP = 0, UART_CH_DEBUG = 1, UART_CH_COUNT } uart_channel_t;

typedef struct {
    uint32_t rx_bytes;
    uint32_t tx_bytes;
    uint32_t rx_overflow;
} uart_stats_t;

void     uart_driver_init(UART_HandleTypeDef *h1, UART_HandleTypeDef *h2,
                          DMA_HandleTypeDef *d1rx, DMA_HandleTypeDef *d1tx,
                          DMA_HandleTypeDef *d2rx, DMA_HandleTypeDef *d2tx);
void     uart_driver_create_tasks(void);

int      uart_send(uart_channel_t ch, const uint8_t *data, uint16_t len);
uint16_t uart_read(uart_channel_t ch, uint8_t *buf, uint16_t max_len);
uint16_t uart_available(uart_channel_t ch);
void     uart_get_stats(uart_channel_t ch, uart_stats_t *out);

void uart_idle_isr(uart_channel_t ch);   /* 在 stm32f4xx_it.c 中调用 */

#endif /* UART_DRIVER_H */
