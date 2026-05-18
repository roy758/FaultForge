#ifndef COMM_MANAGER_H
#define COMM_MANAGER_H

#include <stdint.h>
#include <stdbool.h>

void comm_manager_init(void);
void comm_manager_create_tasks(void);

int  comm_send_data(const uint8_t *data, uint8_t len);
bool comm_is_link_online(void);

#endif /* COMM_MANAGER_H */
