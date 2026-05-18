#ifndef MAIN_H
#define MAIN_H

#include "stm32f4xx_hal.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"

/* LED：PC13（黑板常见位置）*/
#define LED_Pin       GPIO_PIN_13
#define LED_GPIO_Port GPIOC

extern UART_HandleTypeDef huart1;
extern UART_HandleTypeDef huart2;
extern IWDG_HandleTypeDef hiwdg;
extern DMA_HandleTypeDef  hdma_usart1_rx;
extern DMA_HandleTypeDef  hdma_usart1_tx;
extern DMA_HandleTypeDef  hdma_usart2_rx;
extern DMA_HandleTypeDef  hdma_usart2_tx;

void Error_Handler(void);

#endif /* MAIN_H */
