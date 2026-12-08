#pragma once

#include <stdbool.h>

struct hwed_hypr;

struct hwed_hypr *hwed_hypr_new(void);
void hwed_hypr_free(struct hwed_hypr *h);
int hwed_hypr_event_fd(struct hwed_hypr *h);
int hwed_hypr_poll(struct hwed_hypr *h);
void hwed_hypr_tick(struct hwed_hypr *h);

bool hwed_hypr_any_fullscreen(struct hwed_hypr *h);
bool hwed_hypr_any_window_visible(struct hwed_hypr *h);
bool hwed_hypr_all_monitors_off(struct hwed_hypr *h);
bool hwed_hypr_locked(struct hwed_hypr *h);
bool hwed_hypr_animations_off(struct hwed_hypr *h);
int hwed_hypr_monitor_count(struct hwed_hypr *h);
const char *hwed_hypr_covered_names(struct hwed_hypr *h);
void hwed_hypr_refresh(struct hwed_hypr *h);
void hwed_hypr_refresh_clients(struct hwed_hypr *h);
void hwed_hypr_refresh_monitors(struct hwed_hypr *h);
