#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "protocol.h"
#include "uart_bridge.h"
#include "mqtt_bridge.h"
#include "link_monitor.h"

#define TAG "main"

/* ── MQTT 下行指令处理：封装为协议帧转发给 STM32 ────────────── */
static void on_mqtt_cmd(const char *data, int len)
{
    uart_bridge_send(FRAME_CMD_DOWN, (const uint8_t *)data, (uint8_t)len);
}

void app_main(void)
{
    ESP_LOGI(TAG, "=== gateway booting (v2 multi-file) ===");

    ESP_ERROR_CHECK(nvs_flash_init());

    link_monitor_init();
    uart_bridge_init();
    mqtt_bridge_init();
    mqtt_bridge_set_cmd_callback(on_mqtt_cmd);

    /* 任务优先级：rx(5) > tx(4) > mqtt(3) > link_mon(1) */
    xTaskCreate(uart_rx_task,      "uart_rx",  4096, NULL, 5, NULL);
    xTaskCreate(uart_tx_task,      "uart_tx",  4096, NULL, 4, NULL);
    xTaskCreate(mqtt_bridge_task,  "mqtt",     4096, NULL, 3, NULL);
    xTaskCreate(link_monitor_task, "link_mon", 4096, NULL, 1, NULL);
}
