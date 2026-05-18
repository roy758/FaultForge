#include "link_monitor.h"
#include "mqtt_bridge.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdio.h>
#include <string.h>

#define TAG              "link_mon"
#define STM32_TIMEOUT_MS 5000U

static volatile int64_t  s_last_seen_us   = 0;
static volatile bool     s_was_online      = false;

void link_monitor_init(void)
{
    s_last_seen_us = 0;
    s_was_online   = false;
}

void link_monitor_update_stm32(void)
{
    s_last_seen_us = esp_timer_get_time();
}

bool link_monitor_stm32_online(void)
{
    if (s_last_seen_us == 0) return false;
    int64_t elapsed_ms = (esp_timer_get_time() - s_last_seen_us) / 1000;
    return elapsed_ms < (int64_t)STM32_TIMEOUT_MS;
}

uint32_t link_monitor_offline_seconds(void)
{
    if (s_last_seen_us == 0) return UINT32_MAX;
    int64_t elapsed_ms = (esp_timer_get_time() - s_last_seen_us) / 1000;
    return (elapsed_ms >= (int64_t)STM32_TIMEOUT_MS)
           ? (uint32_t)(elapsed_ms / 1000) : 0;
}

void link_monitor_task(void *arg)
{
    (void)arg;
    char json[128];

    for (;;)
    {
        bool online = link_monitor_stm32_online();

        if (online && !s_was_online) {
            /* 上线事件 */
            uint32_t down_s = link_monitor_offline_seconds();
            int n = snprintf(json, sizeof(json),
                "{\"source\":\"esp32\",\"event\":\"stm32_online\","
                "\"downtime_s\":%lu}", (unsigned long)down_s);
            mqtt_bridge_publish((const uint8_t *)json, (uint16_t)n);
            ESP_LOGI(TAG, "STM32 online (was offline %lu s)", (unsigned long)down_s);
            s_was_online = true;
        } else if (!online && s_was_online) {
            /* 离线事件 */
            int64_t last_ms = s_last_seen_us / 1000;
            int n = snprintf(json, sizeof(json),
                "{\"source\":\"esp32\",\"event\":\"stm32_offline\","
                "\"last_seen\":%lld}", (long long)last_ms);
            mqtt_bridge_publish((const uint8_t *)json, (uint16_t)n);
            ESP_LOGW(TAG, "STM32 offline");
            s_was_online = false;
        }

        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
