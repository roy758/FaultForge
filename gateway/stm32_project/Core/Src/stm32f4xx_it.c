#include "main.h"
#include "stm32f4xx_it.h"
#include "uart_driver.h"

/* ── 系统异常处理 ───────────────────────────────────────────── */
void NMI_Handler(void)           { while (1) {} }
void HardFault_Handler(void)     { while (1) {} }
void MemManage_Handler(void)     { while (1) {} }
void BusFault_Handler(void)      { while (1) {} }
void UsageFault_Handler(void)    { while (1) {} }
void DebugMon_Handler(void)      {}

/* FreeRTOS 占用的异常（由 CMSIS-RTOS 提供实现）*/
/* void SVC_Handler(void);        */
/* void PendSV_Handler(void);     */
/* void SysTick_Handler(void);    */

/* ── DMA 中断（HAL 统一处理）─────────────────────────────── */
void DMA2_Stream2_IRQHandler(void) { HAL_DMA_IRQHandler(&hdma_usart1_rx); }
void DMA2_Stream7_IRQHandler(void) { HAL_DMA_IRQHandler(&hdma_usart1_tx); }
void DMA1_Stream5_IRQHandler(void) { HAL_DMA_IRQHandler(&hdma_usart2_rx); }
void DMA1_Stream6_IRQHandler(void) { HAL_DMA_IRQHandler(&hdma_usart2_tx); }

/* ── USART1 中断（ESP32 通信口）────────────────────────────── */
void USART1_IRQHandler(void)
{
    /* 先处理 IDLE（uart_driver 统计 + 通知任务）*/
    uart_idle_isr(UART_CH_ESP);
    /* 再交给 HAL（处理 TC/ERR 等）*/
    HAL_UART_IRQHandler(&huart1);
}

/* ── USART2 中断（调试串口）────────────────────────────────── */
void USART2_IRQHandler(void)
{
    uart_idle_isr(UART_CH_DEBUG);
    HAL_UART_IRQHandler(&huart2);
}
