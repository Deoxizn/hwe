#pragma once

struct hwed_watch;

struct hwed_watch *hwed_watch_new(void);
void hwed_watch_free(struct hwed_watch *w);
int hwed_watch_fd(struct hwed_watch *w);
int hwed_watch_poll(struct hwed_watch *w);

int hwed_watch_resolve_current(char *buf, unsigned long len);
int hwed_watch_set_current(const char *path);
