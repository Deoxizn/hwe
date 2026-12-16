#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "display_state.h"

struct hwe_wayland;
struct hwe_egl;
struct hwe_output;
struct hwe_mpv;

typedef struct hwe_output {
    struct hwe_wayland *owner;
    uint32_t registry_name;
    struct wl_callback *frame_callback;
    struct wl_output *wl_output;
    char name[128];
    int32_t width;
    int32_t height;
    int32_t scale;
    int32_t preferred_scale;
    int32_t buffer_w;
    int32_t buffer_h;
    int configured;
    int frame_pending;
    int frame_ready;
    /* A scoped-stopped output released its surface (buffer detached) so the
     * shell's per-output still shows; the next drawn frame re-attaches. */
    int released;
    int skip_render;
    int drm_off;
    /* Per-output fit (hwe_fit_t), -1 when no caller chose one. */
    int fit;
    /* The last draw was a frame of a running fade, so the next frame
     * callback draws again. */
    int fading;
    /* The opaque region of the surface, and the size that it covers. */
    int opaque;
    int32_t opaque_w;
    int32_t opaque_h;
    int64_t drm_checked_ms;
    hwe_drm_connector_t drm_conn;
    uint64_t swaps;
    uint64_t intro_swaps; /* since the renderer was last given an intro */
    uint64_t swap_failures;
    struct wl_surface *surface;
    struct zwlr_layer_surface_v1 *layer;
    struct wl_egl_window *egl_window;
    struct wp_viewport *viewport;
    struct wp_fractional_scale_v1 *fractional;
    void *egl_surface;
    int egl_w;
    int egl_h;
    int swap_interval_set;
    /* Per-output video (Part 2): a lazily created mpv instance that plays
     * this output's own video. NULL until this output first plays video;
     * creation is expensive (EGL/CUDA init) so it never happens at startup.
     * The shared global video in hwe_app_t covers outputs with no mpv. */
    struct hwe_mpv *mpv;
    char path[4096]; /* video path for this output ("" when none) */
    char kind[16];   /* "video" | "" */
    bool paused;     /* per-output pause (fullscreen on this monitor) */
    /* A scoped stop turned this output's video off: the global video does not
     * show here either. Cleared by the next load for this output, or by a
     * global load. */
    bool video_off;
    struct hwe_output *next;
} hwe_output_t;

struct hwe_wayland *hwe_wayland_new(void);
void hwe_wayland_free(struct hwe_wayland *wl);
void hwe_wayland_destroy_outputs(struct hwe_wayland *wl);
void hwe_wayland_set_egl(struct hwe_wayland *wl, struct hwe_egl *egl);
void hwe_wayland_attach_egl(struct hwe_wayland *wl, struct hwe_egl *egl);

struct wl_display *hwe_wayland_display(struct hwe_wayland *wl);
int hwe_wayland_fd(struct hwe_wayland *wl);
int hwe_wayland_dispatch(struct hwe_wayland *wl);
int hwe_wayland_dispatch_pending(struct hwe_wayland *wl);
int hwe_wayland_prepare_read(struct hwe_wayland *wl, bool *want_write);
void hwe_wayland_cancel_read(struct hwe_wayland *wl);
int hwe_wayland_finish_read(struct hwe_wayland *wl, bool readable, bool writable);
void hwe_wayland_flush(struct hwe_wayland *wl);

void hwe_wayland_request_render(void *opaque);
void hwe_wayland_render_pending(struct hwe_wayland *wl);
bool hwe_wayland_has_pending_retry(struct hwe_wayland *wl);
void hwe_wayland_set_skipped(struct hwe_wayland *wl, const char *names);
void hwe_wayland_skipped_list(struct hwe_wayland *wl, char *out, size_t out_len);

hwe_output_t *hwe_wayland_outputs(struct hwe_wayland *wl);
hwe_output_t *hwe_wayland_output_by_name(struct hwe_wayland *wl, const char *name);
int hwe_wayland_output_count(struct hwe_wayland *wl);
void hwe_wayland_mark_intro(struct hwe_wayland *wl);

void hwe_output_buffer_size(const hwe_output_t *out, int *w, int *h);
void hwe_wayland_outputs_max_size(struct hwe_wayland *wl, int *w, int *h);
