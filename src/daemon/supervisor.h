#pragma once

#include <stdbool.h>

struct hwed_supervisor;

struct hwed_supervisor *hwed_supervisor_new(const char *daemon_socket);
void hwed_supervisor_free(struct hwed_supervisor *s);

/* Spawns the renderer without waiting for its socket so daemon init can overlap. */
int hwed_supervisor_prewarm(struct hwed_supervisor *s);
/* Returns 0 when the renderer has its socket, 1 while a slow renderer still
 * starts, and -1 on failure. */
int hwed_supervisor_ensure_running(struct hwed_supervisor *s);
/* Returns 1 once a renderer that was still starting has its socket. */
int hwed_supervisor_poll_start(struct hwed_supervisor *s);
bool hwed_supervisor_starting(struct hwed_supervisor *s);
void hwed_supervisor_reap(struct hwed_supervisor *s);
void hwed_supervisor_stop(struct hwed_supervisor *s);

int hwed_supervisor_send(struct hwed_supervisor *s, const char *line, char *reply,
                         unsigned long reply_len);
/* output is NULL for an all-outputs load, or an output name for a load scoped
 * to that output only. */
int hwed_supervisor_load(struct hwed_supervisor *s, const char *path, const char *kind,
                         const char *from, bool hold, const char *output, const char *fit);
int hwed_supervisor_pause(struct hwed_supervisor *s);
int hwed_supervisor_resume(struct hwed_supervisor *s);
int hwed_supervisor_feed_start(struct hwed_supervisor *s);
int hwed_supervisor_feed_stop(struct hwed_supervisor *s);
int hwed_supervisor_stop_render(struct hwed_supervisor *s);
int hwed_supervisor_stop_output(struct hwed_supervisor *s, const char *output);
int hwed_supervisor_intro_show(struct hwed_supervisor *s);
int hwed_supervisor_fade(struct hwed_supervisor *s, int ms);
int hwed_render_is_alive(struct hwed_supervisor *s);
