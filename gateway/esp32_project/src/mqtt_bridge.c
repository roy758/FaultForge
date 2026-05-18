#include "mqtt_bridge.h"
#include "uart_bridge.h"
#include "link_monitor.h"
#include "protocol.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "mqtt_client.h"
#include "nvs_flash.h"

#include <string.h>
#include <stdio.h>

#define TAG             "mqtt_bridge"
#define MQTT_BROKER_URI "mqtt://10.216.163.94:1883"
#define TOPIC_UP        "device/data"
#define TOPIC_DOWN      "device/cmd"
#define WIFI_SSID       "OPPO Find X7"
#define WIFI_PASSWORD   "n9zjqmuw"
#define DEVICE_ID_ESP32 0x01U

static esp_mqtt_client_handle_t s_client   = NULL;
static EventGroupHandle_t       s_evt_grp;
static StaticEventGroup_t       s_evt_grp_buf;
#define MQTT_CONNECTED_BIT BIT0

static mqtt_cmd_cb_t s_cmd_cb = NULL;
static uint32_t      s_esp_hb_seq = 0;

/* ── MQTT 事件回调 ───────────────────────────────────────────── */
static void mqtt_event_handler(void *arg, esp_event_base_t base,
                               int32_t event_id, void *event_data)
{
    esp_mqtt_event_handle_t ev = event_data;
    switch (ev->event_id)
    {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "MQTT connected");
        esp_mqtt_client_subscribe(ev->client, TOPIC_DOWN, 0);
        xEventGroupSetBits(s_evt_grp, MQTT_CONNECTED_BIT);
        break;

    case MQTT_EVENT_DISCONNECTED:
        ESP_LOGI(TAG, "MQTT disconnected");
        xEventGroupClearBits(s_evt_grp, MQTT_CONNECTED_BIT);
        break;

    case MQTT_EVENT_DATA:
        if (strncmp(ev->topic, TOPIC_DOWN, ev->topic_len) == 0 && s_cmd_cb) {
            /* 将 MQTT 指令封装为协议帧发给 STM32 */
            s_cmd_cb(ev->data, ev->data_len);
        }
        break;

    default:
        break;
    }
}

/* ── WiFi 事件 ──────────────────────────────────────────────── */
static void wifi_event_handler(void *arg, esp_event_base_t base,
                               int32_t event_id, void *event_data)
{
    if (base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        ESP_LOGI(TAG, "WiFi disconnected, reconnecting...");
        esp_wifi_connect();
    } else if (base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = event_data;
        ESP_LOGI(TAG, "WiFi OK IP: " IPSTR, IP2STR(&ev->ip_info.ip));
        /* s_client 已在 mqtt_bridge_init 里创建，这里只负责启动 */
        esp_mqtt_client_start(s_client);
    }
}

/* ── 初始化（WiFi + 事件循环）──────────────────────────────── */
void mqtt_bridge_init(void)
{
    s_evt_grp = xEventGroupCreateStatic(&s_evt_grp_buf);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t wifi_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wifi_cfg));
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                               wifi_event_handler, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                               wifi_event_handler, NULL);

    wifi_config_t sta_cfg = { .sta = { .ssid = WIFI_SSID,
                                        .password = WIFI_PASSWORD } };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_LOGI(TAG, "WiFi connecting to %s", WIFI_SSID);
    esp_wifi_connect();

    /* MQTT 客户端在此创建（不在事件回调里），避免事件任务栈溢出 */
    esp_mqtt_client_config_t mqtt_cfg = {
        .broker.address.uri = MQTT_BROKER_URI,
    };
    s_client = esp_mqtt_client_init(&mqtt_cfg);
    esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID,
                                   mqtt_event_handler, NULL);
}

/* ── 发布 JSON 到 device/data ───────────────────────────────── */
void mqtt_bridge_publish(const uint8_t *json, uint16_t len)
{
    if (!s_client) return;
    EventBits_t bits = xEventGroupGetBits(s_evt_grp);
    if (!(bits & MQTT_CONNECTED_BIT)) return;
    esp_mqtt_client_publish(s_client, TOPIC_UP, (const char *)json, len, 0, 0);
}

void mqtt_bridge_set_cmd_callback(mqtt_cmd_cb_t cb)
{
    s_cmd_cb = cb;
}

/* ── MQTT 任务：心跳上报（ESP32 自身 + 对 STM32 的心跳探测）── */
void mqtt_bridge_task(void *arg)
{
    (void)arg;
    char   json_buf[192];
    uint32_t esp_hb_tick  = 0;
    uint32_t stm32_hb_tick = 0;

    for (;;)
    {
        /* 等待 MQTT 连接 */
        xEventGroupWaitBits(s_evt_grp, MQTT_CONNECTED_BIT,
                            pdFALSE, pdTRUE, portMAX_DELAY);

        uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);

        /* ESP32 自身心跳（每 1s）*/
        if ((now_ms - esp_hb_tick) >= 1000U) {
            esp_hb_tick = now_ms;
            uint32_t uptime_s  = (uint32_t)(esp_timer_get_time() / 1000000);
            uint32_t free_heap = esp_get_free_heap_size();
            int n = snprintf(json_buf, sizeof(json_buf),
                "{\"source\":\"esp32\",\"type\":\"heartbeat\","
                "\"seq\":%lu,\"uptime_s\":%lu,\"free_heap\":%lu,"
                "\"stm32_online\":%s}",
                (unsigned long)s_esp_hb_seq++,
                (unsigned long)uptime_s,
                (unsigned long)free_heap,
                link_monitor_stm32_online() ? "true" : "false");
            mqtt_bridge_publish((const uint8_t *)json_buf, (uint16_t)n);
            ESP_LOGI(TAG, "ESP32 heartbeat seq=%lu", (unsigned long)(s_esp_hb_seq - 1));
        }

        /* 对 STM32 的心跳探测（每 2s）*/
        if ((now_ms - stm32_hb_tick) >= 2000U) {
            stm32_hb_tick = now_ms;
            proto_heartbeat_payload_t hb = {
                .device_id = DEVICE_ID_ESP32,
                .seq       = s_esp_hb_seq,
                .uptime_s  = (uint32_t)(esp_timer_get_time() / 1000000),
            };
            uart_bridge_send(FRAME_HEARTBEAT,
                             (const uint8_t *)&hb, sizeof(hb));
        }

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
