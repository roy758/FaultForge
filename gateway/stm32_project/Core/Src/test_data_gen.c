#include "test_data_gen.h"
#include "comm_manager.h"
#include "uart_driver.h"
#include "main.h"
#include "FreeRTOS.h"
#include "task.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

static uint32_t     s_seq  = 0;
static StaticTask_t s_tcb;
static StackType_t  s_stack[512];

static volatile test_mode_t s_mode = TEST_MODE_SINE;

void test_data_gen_init(void) { s_seq = 0; s_mode = TEST_MODE_SINE; }

void test_data_gen_set_mode(test_mode_t mode) { s_mode = mode; }

static void gen_task(void *arg)
{
    (void)arg;
    char payload[128], debug_line[160];

    for (;;) {
        uint32_t tick = (uint32_t)xTaskGetTickCount();

        if (s_mode == TEST_MODE_HELLO) {
            int plen = snprintf(payload, sizeof(payload),
                "{\"msg\":\"hello by stm32\",\"seq\":%lu}", (unsigned long)s_seq);
            comm_send_data((const uint8_t *)payload, (uint8_t)plen);

            int dlen = snprintf(debug_line, sizeof(debug_line),
                "[HELLO] seq=%lu  %s\r\n", (unsigned long)s_seq, payload);
            uart_send(UART_CH_DEBUG, (const uint8_t *)debug_line, (uint16_t)dlen);

            s_seq++;
            vTaskDelay(pdMS_TO_TICKS(500));

        } else {
            /* 周期 5 s 的正弦，幅值 [-1.0, 1.0] */
            float value = sinf(2.0f * 3.14159f * (float)tick / 5000.0f);

            int plen = snprintf(payload, sizeof(payload),
                "{\"value\":%.3f,\"seq\":%lu}", (double)value, (unsigned long)s_seq);
            comm_send_data((const uint8_t *)payload, (uint8_t)plen);

            /* 串口打印正弦值，供串口监视器查看 */
            int dlen = snprintf(debug_line, sizeof(debug_line),
                "[SINE] seq=%lu  value=%.3f\r\n", (unsigned long)s_seq, (double)value);
            uart_send(UART_CH_DEBUG, (const uint8_t *)debug_line, (uint16_t)dlen);

            s_seq++;
            vTaskDelay(pdMS_TO_TICKS(200));
        }
    }
}

void test_data_gen_create_task(void)
{
    xTaskCreateStatic(gen_task, "testGen", 512, NULL, 2, s_stack, &s_tcb);
}
