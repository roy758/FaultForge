#include "test_data_gen.h"
#include "comm_manager.h"
#include "uart_driver.h"
#include "FreeRTOS.h"
#include "task.h"
#include <stdio.h>
#include <math.h>

static uint32_t              s_seq  = 0;
static volatile test_mode_t  s_mode = TEST_MODE_HELLO;

void test_data_gen_init(void)              { s_seq = 0; s_mode = TEST_MODE_HELLO; }
void test_data_gen_set_mode(test_mode_t m) { s_mode = m; }

static void gen_task(void *arg)
{
    (void)arg;
    char payload[128];

    for (;;) {
        uint32_t tick = (uint32_t)xTaskGetTickCount();

        if (s_mode == TEST_MODE_HELLO) {
            int n = snprintf(payload, sizeof(payload),
                             "{\"msg\":\"hello from stm32\",\"seq\":%lu}",
                             (unsigned long)s_seq);
            comm_send_data((const uint8_t *)payload, (uint8_t)n);
            uart_debug_printf("[HELLO] seq=%-4lu  %s\r\n",
                              (unsigned long)s_seq, payload);
            s_seq++;
            vTaskDelay(pdMS_TO_TICKS(500));

        } else {
            /* 周期 5s 正弦，幅值 [-1, 1] */
            float val = sinf(2.0f * 3.14159265f * (float)tick / 5000.0f);
            int n = snprintf(payload, sizeof(payload),
                             "{\"value\":%.3f,\"seq\":%lu}",
                             (double)val, (unsigned long)s_seq);
            comm_send_data((const uint8_t *)payload, (uint8_t)n);
            uart_debug_printf("[SINE] %.3f  seq=%lu\r\n",
                              (double)val, (unsigned long)s_seq);
            s_seq++;
            vTaskDelay(pdMS_TO_TICKS(200));
        }
    }
}

void test_data_gen_create_task(void)
{
    xTaskCreate(gen_task, "test_gen", 384, NULL, 2, NULL);
}
