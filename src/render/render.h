#pragma once

#include <stdbool.h>

struct hwe_wayland;
struct hwe_egl;
struct hwe_mpv;
struct hwe_still;
struct hwe_render_ipc;
struct hwe_feed;

typedef struct hwe_app {
    struct hwe_wayland *wl;
    struct hwe_egl *egl;
    /* The shared global video instance: the no-Wallcraft single video, and
     * one-shot intros. Outputs with their own video carry their instance on
     * hwe_output_t instead; see hwe_wayland.h. */
    struct hwe_mpv *mpv;
    struct hwe_still *still;
    struct hwe_still *transition;
    struct hwe_render_ipc *ipc;
    struct hwe_feed *feed;
    bool running;
    bool paused;
    bool feeding;
    bool intro;
    bool intro_waiting;
    bool preparing;
    int fade_ms;
    char current_path[4096];
    char current_kind[16];
} hwe_app_t;

hwe_app_t *hwe_app_get(void);

/* The mpv the lock feed publishes from: the primary output's video (first
 * output with its own video), else the shared global video. First pass only:
 * all lock outputs show this one video. */
struct hwe_mpv *hwe_app_feed_mpv(void);

void hwe_app_request_render(void);
void hwe_app_on_outputs_changed(void);
