#ifndef COMM_MANAGER_H
#define COMM_MANAGER_H

#include "protocol.h"
#include <stdint.h>

typedef enum { LINK_ONLINE = 0, LINK_OFFLINE } link_state_t;

void         comm_manager_init(void);
void         comm_manager_create_tasks(void);

void         comm_esp_rx_feed(const uint8_t *data, uint16_t len);
void         comm_debug_rx_feed(const uint8_t *data, uint16_t len);

int          comm_send_to_esp(proto_frame_type_t type,
                               const uint8_t *data, uint8_t len);
int          comm_send_data(const uint8_t *payload, uint8_t len);
link_state_t comm_get_link_state(void);

void         comm_protocol_task_entry(void *arg);

#endif /* COMM_MANAGER_H */
