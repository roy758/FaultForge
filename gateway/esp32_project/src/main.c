#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "nvs_flash.h"
#include "mqtt_client.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include <stdio.h>
#include <string.h>

/* ── 用户配置区（烧录前修改） ────────────────────────────────────────── */
#define WIFI_SSID        "OPPO Find X7"
#define WIFI_PASSWORD    "n9zjqmuw"
#define MQTT_BROKER_URI  "mqtt://10.228.242.94:1883" /* 上位机 IP */

/* MQTT 主题约定 */
#define TOPIC_UP    "device/data"  /* ESP32 → 上位机 */
#define TOPIC_DOWN  "device/cmd"   /* 上位机 → ESP32 → STM32 */

/* STM32 ↔ ESP32 UART 配置 */
#define UART_PORT_NUM   UART_NUM_1
#define UART_BAUD_RATE  115200
#define UART_RX_PIN     18
#define UART_TX_PIN     17
#define UART_BUF_SIZE   1024

/* 心跳上报间隔（毫秒） */
#define HEARTBEAT_INTERVAL_MS  1000

/* ── 内部变量 ──────────────────────────────────────────────────────────── */
static const char *TAG = "gateway";
static EventGroupHandle_t s_wifi_event_group;
static esp_mqtt_client_handle_t s_mqtt_client = NULL;
#define WIFI_CONNECTED_BIT   BIT0
#define MQTT_CONNECTED_BIT   BIT1

/* ── UART 初始化 ────────────────────────────────────────────────────────── */
static void uart_init(void)
{
    uart_config_t cfg = {
        .baud_rate  = UART_BAUD_RATE,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
    };
    uart_driver_install(UART_PORT_NUM, UART_BUF_SIZE * 2, 0, 0, NULL, 0);
    uart_param_config(UART_PORT_NUM, &cfg);
    uart_set_pin(UART_PORT_NUM, UART_TX_PIN, UART_RX_PIN,
                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
}

/* ── MQTT 事件回调 ──────────────────────────────────────────────────────── */
static void mqtt_event_handler(void *arg, esp_event_base_t base,
                               int32_t event_id, void *event_data)
{
    esp_mqtt_event_handle_t event = event_data;
    switch (event->event_id)
    {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "MQTT connected");
        esp_mqtt_client_subscribe(event->client, TOPIC_DOWN, 0);
        xEventGroupSetBits(s_wifi_event_group, MQTT_CONNECTED_BIT);
        break;
    case MQTT_EVENT_DISCONNECTED:
        ESP_LOGI(TAG, "MQTT disconnected");
        xEventGroupClearBits(s_wifi_event_group, MQTT_CONNECTED_BIT);
        break;
    case MQTT_EVENT_DATA:
        /* 上位机指令下行 → 转发给 STM32 */
        if (strncmp(event->topic, TOPIC_DOWN, event->topic_len) == 0)
        {
            uart_write_bytes(UART_PORT_NUM, event->data, event->data_len);
            uart_write_bytes(UART_PORT_NUM, "\n", 1);
        }
        break;
    default:
        break;
    }
}

/* ── MQTT 初始化 ────────────────────────────────────────────────────────── */
static void mqtt_init(void)
{
    esp_mqtt_client_config_t cfg = {
        .broker.address.uri = MQTT_BROKER_URI,
    };
    s_mqtt_client = esp_mqtt_client_init(&cfg);
    esp_mqtt_client_register_event(s_mqtt_client, ESP_EVENT_ANY_ID,
                                   mqtt_event_handler, NULL);
    esp_mqtt_client_start(s_mqtt_client);
}

/* ── WiFi 事件处理 ──────────────────────────────────────────────────────── */
static void wifi_event_handler(void *arg, esp_event_base_t base,
                               int32_t event_id, void *event_data)
{
    if (base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED)
    {
        ESP_LOGI(TAG, "WiFi disconnected, reconnecting...");
        esp_wifi_connect();
    }
    else if (base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP)
    {
        ip_event_got_ip_t *ev = event_data;
        ESP_LOGI(TAG, "WiFi OK  IP: " IPSTR, IP2STR(&ev->ip_info.ip));
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
        mqtt_init();
    }
}

/* ── WiFi 初始化 ────────────────────────────────────────────────────────── */
static void wifi_init(void)
{
    s_wifi_event_group = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                               wifi_event_handler, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                               wifi_event_handler, NULL);

    wifi_config_t wifi_cfg = {
        .sta = {
            .ssid     = WIFI_SSID,
            .password = WIFI_PASSWORD,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_connect();
}

/* ── STM32 数据上行任务 ─────────────────────────────────────────────────── */
static void uart_to_mqtt_task(void *arg)
{
    uint8_t buf[UART_BUF_SIZE];
    for (;;)
    {
        int len = uart_read_bytes(UART_PORT_NUM, buf,
                                  UART_BUF_SIZE - 1, pdMS_TO_TICKS(20));
        if (len > 0 && s_mqtt_client)
        {
            buf[len] = '\0';
            esp_mqtt_client_publish(s_mqtt_client, TOPIC_UP,
                                    (char *)buf, len, 0, 0);
        }
    }
}

/* ── 心跳上报任务（每秒向上位机发送一帧） ────────────────────────────────── */
static void heartbeat_task(void *arg)
{
    /* 等待 MQTT 连接就绪后再开始发送 */
    xEventGroupWaitBits(s_wifi_event_group, MQTT_CONNECTED_BIT,
                        pdFALSE, pdTRUE, portMAX_DELAY);

    uint32_t seq = 0;
    char buf[128];

    for (;;)
    {
        uint32_t uptime_s  = (uint32_t)(esp_timer_get_time() / 1000000);
        uint32_t free_heap = esp_get_free_heap_size();

        int len = snprintf(buf, sizeof(buf),
                           "{\"seq\":%lu,\"uptime_s\":%lu,\"free_heap\":%lu}",
                           (unsigned long)seq,
                           (unsigned long)uptime_s,
                           (unsigned long)free_heap);

        esp_mqtt_client_publish(s_mqtt_client, TOPIC_UP, buf, len, 0, 0);
        ESP_LOGI(TAG, "heartbeat -> %s", buf);

        seq++;
        vTaskDelay(pdMS_TO_TICKS(HEARTBEAT_INTERVAL_MS));
    }
}

/* ── 入口 ───────────────────────────────────────────────────────────────── */
void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    uart_init();
    wifi_init();
    xTaskCreate(uart_to_mqtt_task, "uart2mqtt", 4096, NULL, 5, NULL);
    xTaskCreate(heartbeat_task,    "heartbeat", 4096, NULL, 4, NULL);
}
