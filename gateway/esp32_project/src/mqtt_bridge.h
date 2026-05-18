#ifndef MQTT_BRIDGE_H
#define MQTT_BRIDGE_H

#include <stdint.h>

void mqtt_bridge_init(void);
void mqtt_bridge_publish(const uint8_t *json, uint16_t len);
void mqtt_bridge_task(void *arg);

/* MQTT 下行指令回调（在 mqtt_bridge.c 内注册，实现在 uart_bridge） */
typedef void (*mqtt_cmd_cb_t)(const char *data, int len);
void mqtt_bridge_set_cmd_callback(mqtt_cmd_cb_t cb);

#endif /* MQTT_BRIDGE_H */
