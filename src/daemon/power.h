#pragma once

#include <stdbool.h>
#include <stdint.h>

struct hwed_power;

struct hwed_power *hwed_power_new(void);
void hwed_power_free(struct hwed_power *p);
int hwed_power_fd_system(struct hwed_power *p);
int64_t hwed_power_retry_at_ms(struct hwed_power *p);
int hwed_power_poll(struct hwed_power *p);

bool hwed_power_on_battery(struct hwed_power *p);
bool hwed_power_locked(struct hwed_power *p);
bool hwed_power_sleeping(struct hwed_power *p);
