#ifndef LINK_MONITOR_H
#define LINK_MONITOR_H

#include <stdbool.h>
#include <stdint.h>

void link_monitor_init(void);

/* uart_rx_task 收到合法帧时调用 */
void link_monitor_update_stm32(void);

bool    link_monitor_stm32_online(void);
uint32_t link_monitor_offline_seconds(void);

/* 链路监控任务（优先级 1）*/
void link_monitor_task(void *arg);

#endif /* LINK_MONITOR_H */
