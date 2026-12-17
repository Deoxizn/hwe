#include "wayland.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>
#include <wayland-egl.h>

#include "display_state.h"
#include "egl.h"
#include "log.h"
#include "mpv.h"
#include "render.h"
#include "still.h"
#include "fractional-scale-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

struct pending_output {
    uint32_t name;
    uint32_t version;
    struct pending_output *next;
};

struct hwe_wayland {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct zwlr_layer_shell_v1 *layer_shell;
    struct wp_viewporter *viewporter;
    struct wp_fractional_scale_manager_v1 *fractional_scale;
    struct hwe_egl *egl;
    hwe_output_t *outputs;
    int output_count;
    bool registry_ready;
    struct pending_output *pending_outputs;
};

static void output_free(struct hwe_wayland *wl, hwe_output_t *out);
static void output_attach_egl(struct hwe_wayland *wl, hwe_output_t *out);

void hwe_output_buffer_size(const hwe_output_t *out, int *w, int *h) {
    int scale120 = out->scale > 0 ? out->scale * 120 : 120;
    if (out->fractional && out->preferred_scale > 0) {
        scale120 = out->preferred_scale;
    }
    if (w) {
        *w = out->width > 0 ? (int)(((int64_t)out->width * scale120 + 119) / 120) : 0;
    }
    if (h) {
        *h = out->height > 0 ? (int)(((int64_t)out->height * scale120 + 119) / 120) : 0;
    }
}

static void output_update_size(hwe_output_t *out) {
    hwe_output_buffer_size(out, &out->buffer_w, &out->buffer_h);
    if (out->fractional && out->viewport && out->width > 0 && out->height > 0) {
        wp_viewport_set_destination(out->viewport, out->width, out->height);
    }
}

static void output_geometry(void *data, struct wl_output *wl_output, int32_t x, int32_t y,
                            int32_t physical_width, int32_t physical_height, int32_t subpixel,
                            const char *make, const char *model, int32_t transform) {
    (void)data;
    (void)wl_output;
    (void)x;
    (void)y;
    (void)physical_width;
    (void)physical_height;
    (void)subpixel;
    (void)make;
    (void)model;
    (void)transform;
    /* wl_output.name carries the compositor connector name, which the
     * daemon uses to match Hyprland monitors. Keep it. */
}

static void output_mode(void *data, struct wl_output *wl_output, uint32_t flags, int32_t width,
                        int32_t height, int32_t refresh) {
    hwe_output_t *out = data;
    (void)wl_output;
    (void)refresh;
    /* Layer configure events provide logical dimensions. Output modes are physical. */
    (void)out;
    (void)flags;
    (void)width;
    (void)height;
}

static void output_done(void *data, struct wl_output *wl_output) {
    (void)data;
    (void)wl_output;
}

static void output_scale(void *data, struct wl_output *wl_output, int32_t factor) {
    hwe_output_t *out = data;
    (void)wl_output;
    if (factor > 0 && factor != out->scale) {
        out->scale = factor;
        HWE_INFO("output %s scale %d", out->name, factor);
        if (out->fractional) {
            return;
        }
        if (out->surface) {
            wl_surface_set_buffer_scale(out->surface, factor);
        }
        output_update_size(out);
        out->frame_pending = 1;
        hwe_app_request_render();
    }
}

static void fractional_preferred_scale(void *data, struct wp_fractional_scale_v1 *fractional,
                                       uint32_t scale) {
    hwe_output_t *out = data;
    (void)fractional;
    if (scale == 0 || (int32_t)scale == out->preferred_scale) {
        return;
    }
    out->preferred_scale = (int32_t)scale;
    output_update_size(out);
    HWE_INFO("output %s preferred scale %d/120", out->name, out->preferred_scale);
    out->frame_pending = 1;
    hwe_app_request_render();
}

static const struct wp_fractional_scale_v1_listener fractional_listener = {
    .preferred_scale = fractional_preferred_scale,
};

static void output_name(void *data, struct wl_output *wl_output, const char *name) {
    hwe_output_t *out = data;
    (void)wl_output;
    if (name && *name && strcmp(out->name, name) != 0) {
        snprintf(out->name, sizeof(out->name), "%s", name);
        hwe_drm_connector_close(&out->drm_conn);
        out->drm_checked_ms = 0;
    }
}

static void output_description(void *data, struct wl_output *wl_output, const char *description) {
    (void)data;
    (void)wl_output;
    (void)description;
}

static const struct wl_output_listener output_listener = {
    .geometry = output_geometry,
    .mode = output_mode,
    .done = output_done,
    .scale = output_scale,
    .name = output_name,
    .description = output_description,
};

static void layer_configure(void *data, struct zwlr_layer_surface_v1 *surface, uint32_t serial,
                            uint32_t width, uint32_t height) {
    hwe_output_t *out = data;
    if (width > 0) {
        out->width = (int32_t)width;
    }
    if (height > 0) {
        out->height = (int32_t)height;
    }
    out->frame_ready = 1;
    output_update_size(out);
    HWE_DEBUG("layer configure %s %dx%d buffer %dx%d", out->name, out->width, out->height,
              out->buffer_w, out->buffer_h);
    zwlr_layer_surface_v1_ack_configure(surface, serial);
    if (!out->configured) {
        out->configured = 1;
        out->frame_pending = 1;
        output_attach_egl(out->owner, out);
        if (out->egl_surface) {
            hwe_app_request_render();
        }
    } else {
        out->frame_pending = 1;
        output_attach_egl(out->owner, out);
        hwe_app_request_render();
    }
}

static void layer_closed(void *data, struct zwlr_layer_surface_v1 *surface) {
    hwe_output_t *out = data;
    (void)surface;
    HWE_WARN("layer surface closed for output %s", out->name);
    output_free(out->owner, out);
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
    .configure = layer_configure,
    .closed = layer_closed,
};

static void frame_done(void *data, struct wl_callback *cb, uint32_t time);

static const struct wl_callback_listener frame_listener = {
    .done = frame_done,
};

static void frame_done(void *data, struct wl_callback *cb, uint32_t time) {
    hwe_output_t *out = data;
    (void)time;
    wl_callback_destroy(cb);
    out->frame_callback = NULL;
    /* Draw the next frame of a running fade when the compositor is ready.
     * mpv frames and state changes start all other draws, so a still that
     * stays on screen does not commit again on each callback. */
    out->frame_ready = 1;
    if (out->fading) {
        out->frame_pending = 1;
    }
}

static hwe_output_t *output_new(struct hwe_wayland *wl, struct wl_output *wl_output, uint32_t name) {
    hwe_output_t *out = calloc(1, sizeof(*out));
    if (out) out->fit = -1;
    struct wl_region *region;
    if (!out) {
        wl_output_destroy(wl_output);
        return NULL;
    }
    out->wl_output = wl_output;
    out->owner = wl;
    out->registry_name = name;
    out->width = 0;
    out->height = 0;
    out->scale = 1;
    out->frame_ready = 1;
    snprintf(out->name, sizeof(out->name), "output-%p", (void *)wl_output);
    wl_output_add_listener(wl_output, &output_listener, out);

    out->surface = wl_compositor_create_surface(wl->compositor);
    if (!out->surface) goto fail;
    wl_surface_set_buffer_scale(out->surface, out->scale > 0 ? out->scale : 1);
    if (wl->viewporter) {
        out->viewport = wp_viewporter_get_viewport(wl->viewporter, out->surface);
    }
    if (wl->fractional_scale && out->viewport) {
        out->fractional =
            wp_fractional_scale_manager_v1_get_fractional_scale(wl->fractional_scale, out->surface);
        if (out->fractional) {
            wp_fractional_scale_v1_add_listener(out->fractional, &fractional_listener, out);
        }
    }
    out->layer = zwlr_layer_shell_v1_get_layer_surface(wl->layer_shell, out->surface, wl_output,
                                                       ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND,
                                                       "hwe-background");
    if (!out->layer) goto fail;
    zwlr_layer_surface_v1_add_listener(out->layer, &layer_listener, out);
    zwlr_layer_surface_v1_set_size(out->layer, 0, 0);
    zwlr_layer_surface_v1_set_anchor(out->layer, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(out->layer, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(out->layer, 0);
    region = wl_compositor_create_region(wl->compositor);
    if (region) {
        wl_surface_set_input_region(out->surface, region);
        wl_region_destroy(region);
    }
    wl_surface_commit(out->surface);

    out->next = wl->outputs;
    wl->outputs = out;
    wl->output_count++;
    return out;
fail:
    output_free(wl, out);
    return NULL;
}

static void output_free(struct hwe_wayland *wl, hwe_output_t *out) {
    hwe_app_t *app = hwe_app_get();
    struct hwe_egl *egl = (wl && wl->egl) ? wl->egl : (app ? app->egl : NULL);
    hwe_output_t **link;
    if (out->frame_callback) wl_callback_destroy(out->frame_callback);
    if (out->fractional) {
        wp_fractional_scale_v1_destroy(out->fractional);
    }
    if (out->viewport) {
        wp_viewport_destroy(out->viewport);
    }
    if (egl) {
        hwe_egl_destroy_output(egl, out);
    }
    if (out->egl_window) {
        wl_egl_window_destroy(out->egl_window);
    }
    if (out->layer) {
        zwlr_layer_surface_v1_destroy(out->layer);
    }
    if (out->surface) {
        wl_surface_destroy(out->surface);
    }
    if (out->wl_output) {
        wl_output_destroy(out->wl_output);
    }
    /* A hot-unplugged output drops its own video instance with it. At
     * shutdown the renderer's cleanup frees these first, so this is a
     * no-op there. */
    hwe_mpv_free(out->mpv);
    out->mpv = NULL;
    hwe_drm_connector_close(&out->drm_conn);
    for (link = &wl->outputs; *link; link = &(*link)->next) {
        if (*link == out) {
            *link = out->next;
            wl->output_count--;
            break;
        }
    }
    free(out);
}

static void registry_global(void *data, struct wl_registry *registry, uint32_t name,
                            const char *interface, uint32_t version) {
    struct hwe_wayland *wl = data;
    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        if (version >= 3) {
            wl->compositor = wl_registry_bind(registry, name, &wl_compositor_interface,
                                               version >= 4 ? 4 : version);
        }
    } else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
        wl->layer_shell = wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, 1);
    } else if (strcmp(interface, wp_viewporter_interface.name) == 0) {
        wl->viewporter = wl_registry_bind(registry, name, &wp_viewporter_interface, 1);
    } else if (strcmp(interface, wp_fractional_scale_manager_v1_interface.name) == 0) {
        wl->fractional_scale = wl_registry_bind(registry, name, &wp_fractional_scale_manager_v1_interface, 1);
    } else if (strcmp(interface, wl_output_interface.name) == 0) {
        uint32_t v = version >= 4 ? 4 : version;
        if (wl->registry_ready && wl->compositor && wl->layer_shell) {
            struct wl_output *wo = wl_registry_bind(registry, name, &wl_output_interface, v);
            if (wo) output_new(wl, wo, name);
        } else {
            struct pending_output *pending = calloc(1, sizeof(*pending));
            if (pending) {
                *pending = (struct pending_output){name, v, wl->pending_outputs};
                wl->pending_outputs = pending;
            }
        }
    }
}

/* Bind all initial globals before the output surfaces use optional protocols. */
static void create_pending_outputs(struct hwe_wayland *wl) {
    wl->registry_ready = true;
    while (wl->pending_outputs) {
        struct pending_output *pending = wl->pending_outputs;
        wl->pending_outputs = pending->next;
        struct wl_output *wo = wl_registry_bind(wl->registry, pending->name,
                                                &wl_output_interface, pending->version);
        if (wo) output_new(wl, wo, pending->name);
        free(pending);
    }
}

static void registry_global_remove(void *data, struct wl_registry *registry, uint32_t name) {
    struct hwe_wayland *wl = data;
    (void)registry;
    for (struct pending_output **link = &wl->pending_outputs; *link; link = &(*link)->next) {
        if ((*link)->name == name) {
            struct pending_output *pending = *link;
            *link = pending->next;
            free(pending);
            return;
        }
    }
    for (hwe_output_t *out = wl->outputs; out; out = out->next) {
        if (out->registry_name == name) {
            output_free(wl, out);
            break;
        }
    }
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

struct hwe_wayland *hwe_wayland_new(void) {
    struct hwe_wayland *wl = calloc(1, sizeof(*wl));
    if (!wl) {
        return NULL;
    }
    wl->display = wl_display_connect(NULL);
    if (!wl->display) {
        HWE_ERROR("wl_display_connect failed");
        free(wl);
        return NULL;
    }
    wl->registry = wl_display_get_registry(wl->display);
    wl_registry_add_listener(wl->registry, &registry_listener, wl);
    if (wl_display_roundtrip(wl->display) < 0 || !wl->compositor || !wl->layer_shell) {
        HWE_ERROR("compositor lacks wl_compositor or wlr-layer-shell");
        hwe_wayland_free(wl);
        return NULL;
    }
    create_pending_outputs(wl);
    if (wl_display_roundtrip(wl->display) < 0) {
        hwe_wayland_free(wl);
        return NULL;
    }
    HWE_INFO("wayland ready, outputs=%d", wl->output_count);
    return wl;
}

void hwe_wayland_destroy_outputs(struct hwe_wayland *wl) {
    hwe_output_t *out;
    hwe_output_t *next;
    if (!wl) {
        return;
    }
    while (wl->pending_outputs) {
        struct pending_output *pending = wl->pending_outputs;
        wl->pending_outputs = pending->next;
        free(pending);
    }
    for (out = wl->outputs; out; out = next) {
        next = out->next;
        output_free(wl, out);
    }
}

void hwe_wayland_free(struct hwe_wayland *wl) {
    if (!wl) return;
    hwe_wayland_destroy_outputs(wl);
    if (wl->fractional_scale) {
        wp_fractional_scale_manager_v1_destroy(wl->fractional_scale);
    }
    if (wl->viewporter) {
        wp_viewporter_destroy(wl->viewporter);
    }
    if (wl->layer_shell) {
        zwlr_layer_shell_v1_destroy(wl->layer_shell);
    }
    if (wl->compositor) {
        wl_compositor_destroy(wl->compositor);
    }
    if (wl->registry) {
        wl_registry_destroy(wl->registry);
    }
    if (wl->display) {
        wl_display_disconnect(wl->display);
    }
    free(wl);
}

void hwe_wayland_set_egl(struct hwe_wayland *wl, struct hwe_egl *egl) {
    if (wl) {
        wl->egl = egl;
    }
}

/* Create the EGL window and surface only once layer_configure has supplied
 * the output's real size. Creating them at a 64x64 placeholder lets
 * egl-wayland v1 latch the first frame to 64x64 and makes egl-wayland2
 * allocate and immediately discard a 64x64 buffer. */
static void output_attach_egl(struct hwe_wayland *wl, hwe_output_t *out) {
    hwe_app_t *app = hwe_app_get();
    struct hwe_egl *egl;
    int w = 0;
    int h = 0;
    if (!wl || !out || !out->configured || out->egl_surface) {
        return;
    }
    egl = wl->egl ? wl->egl : (app ? app->egl : NULL);
    if (!egl) {
        return;
    }
    hwe_output_buffer_size(out, &w, &h);
    if (w <= 0 || h <= 0) {
        return;
    }
    if (!out->egl_window) {
        out->egl_window = wl_egl_window_create(out->surface, w, h);
        if (!out->egl_window) {
            HWE_ERROR("wl_egl_window_create failed for output %s", out->name);
            return;
        }
        out->egl_w = w;
        out->egl_h = h;
    } else if (out->egl_w != w || out->egl_h != h) {
        wl_egl_window_resize(out->egl_window, w, h, 0, 0);
        out->egl_w = w;
        out->egl_h = h;
    }
    out->egl_surface = hwe_egl_create_window_surface(egl, out->egl_window);
    if (out->egl_surface) {
        HWE_INFO("egl surface attached for output %s (%dx%d@%d)", out->name, out->width,
                 out->height, out->scale);
        out->frame_pending = 1;
    } else {
        HWE_ERROR("egl surface attach failed for output %s", out->name);
        wl_egl_window_destroy(out->egl_window);
        out->egl_window = NULL;
        out->egl_w = 0;
        out->egl_h = 0;
    }
}

void hwe_wayland_attach_egl(struct hwe_wayland *wl, struct hwe_egl *egl) {
    hwe_output_t *out;
    if (!wl || !egl) {
        return;
    }
    wl->egl = egl;
    for (out = wl->outputs; out; out = out->next) {
        output_attach_egl(wl, out);
    }
}

struct wl_display *hwe_wayland_display(struct hwe_wayland *wl) {
    return wl ? wl->display : NULL;
}

int hwe_wayland_fd(struct hwe_wayland *wl) {
    return wl && wl->display ? wl_display_get_fd(wl->display) : -1;
}

int hwe_wayland_dispatch(struct hwe_wayland *wl) {
    if (!wl || !wl->display) {
        return -1;
    }
    if (wl_display_prepare_read(wl->display) != 0) {
        if (wl_display_dispatch_pending(wl->display) < 0) {
            return -1;
        }
        return 0;
    }
    if (wl_display_read_events(wl->display) < 0) {
        return -1;
    }
    if (wl_display_dispatch_pending(wl->display) < 0) {
        return -1;
    }
    return 0;
}

int hwe_wayland_dispatch_pending(struct hwe_wayland *wl) {
    return wl ? wl_display_dispatch_pending(wl->display) : -1;
}

/* Arm libwayland's read queue before poll(). Returns 0 when ready to poll,
 * 1 when queued events were dispatched (caller should re-render before sleeping),
 * and -1 on display error. */
int hwe_wayland_prepare_read(struct hwe_wayland *wl, bool *want_write) {
    bool dispatched = false;
    if (!wl || !wl->display) {
        return -1;
    }
    if (want_write) *want_write = false;
    while (wl_display_prepare_read(wl->display) != 0) {
        if (wl_display_dispatch_pending(wl->display) < 0) {
            return -1;
        }
        dispatched = true;
    }
    if (dispatched) {
        wl_display_cancel_read(wl->display);
        return 1;
    }
    if (wl_display_flush(wl->display) < 0) {
        if (errno == EAGAIN) {
            if (want_write) *want_write = true;
        } else {
            wl_display_cancel_read(wl->display);
            return -1;
        }
    }
    return 0;
}

void hwe_wayland_cancel_read(struct hwe_wayland *wl) {
    if (wl && wl->display) {
        wl_display_cancel_read(wl->display);
    }
}

int hwe_wayland_finish_read(struct hwe_wayland *wl, bool readable, bool writable) {
    if (!wl || !wl->display) {
        return -1;
    }
    if (readable) {
        if (wl_display_read_events(wl->display) < 0) {
            return -1;
        }
    } else {
        wl_display_cancel_read(wl->display);
    }
    if (writable && wl_display_flush(wl->display) < 0 && errno != EAGAIN) {
        return -1;
    }
    return wl_display_dispatch_pending(wl->display) < 0 ? -1 : 0;
}

void hwe_wayland_flush(struct hwe_wayland *wl) {
    if (wl && wl->display) {
        wl_display_flush(wl->display);
    }
}

void hwe_wayland_request_render(void *opaque) {
    struct hwe_wayland *wl = opaque ? opaque : (hwe_app_get() ? hwe_app_get()->wl : NULL);
    hwe_output_t *out;
    if (!wl) {
        return;
    }
    for (out = wl->outputs; out; out = out->next) {
        out->frame_pending = 1;
    }
}

static int64_t now_ms(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/* Skip a compositor output whose connector reports DPMS off. Mesa's swap
 * blocks in poll while nothing consumes buffers, which stalls the whole
 * event loop until the screen returns. The state is re-read once per frame
 * interval so the first frame after a blank is not swapped. */
static bool output_drm_off(hwe_output_t *out) {
    int64_t now = now_ms();
    if (now - out->drm_checked_ms > 20) {
        bool off = hwe_drm_connector_state_cached("/sys/class/drm", out->name, &out->drm_conn,
                                                  now) == 1;
        if (off != (out->drm_off != 0)) {
            HWE_INFO("output %s dpms %s", out->name, off ? "off" : "on");
        }
        out->drm_off = off;
        out->drm_checked_ms = now;
    }
    return out->drm_off != 0;
}

void hwe_wayland_set_skipped(struct hwe_wayland *wl, const char *names) {
    hwe_output_t *out;
    bool changed = false;
    if (!wl) {
        return;
    }
    for (out = wl->outputs; out; out = out->next) {
        bool skip = false;
        const char *cursor = names ? names : "";
        while (*cursor) {
            const char *end = strchr(cursor, ',');
            size_t len = end ? (size_t)(end - cursor) : strlen(cursor);
            if (len == strlen(out->name) && strncmp(cursor, out->name, len) == 0) {
                skip = true;
                break;
            }
            cursor = end ? end + 1 : cursor + len;
        }
        if (skip && !out->skip_render) {
            out->skip_render = 1;
            out->frame_pending = 0;
            changed = true;
        } else if (!skip && out->skip_render) {
            out->skip_render = 0;
            out->frame_pending = 1;
            changed = true;
        }
    }
    if (changed) {
        hwe_app_request_render();
    }
}

void hwe_wayland_skipped_list(struct hwe_wayland *wl, char *out, size_t out_len) {
    hwe_output_t *item;
    size_t used = 0;
    if (!out || out_len < 2) {
        return;
    }
    out[0] = '\0';
    for (item = wl ? wl->outputs : NULL; item; item = item->next) {
        if (!item->skip_render && !item->drm_off) {
            continue;
        }
        used += (size_t)snprintf(out + used, out_len - used, "%s%s", used ? "," : "", item->name);
        if (used >= out_len) {
            out[out_len - 1] = '\0';
            return;
        }
    }
}

/* Tell the compositor when the next commit has no transparent pixel, so it can
 * skip what is below the surface and draw it without blending. The surface
 * keeps its alpha channel for still fades. A NULL region marks no pixel as
 * opaque. The commit after this call applies the region. */
static void output_set_opaque(hwe_output_t *out, bool opaque) {
    struct wl_compositor *compositor = out->owner ? out->owner->compositor : NULL;
    struct wl_region *region = NULL;
    if (out->opaque == opaque &&
        (!opaque || (out->opaque_w == out->width && out->opaque_h == out->height))) {
        return;
    }
    if (compositor && out->surface) {
        if (opaque) {
            region = wl_compositor_create_region(compositor);
            if (!region) return;
            wl_region_add(region, 0, 0, out->width, out->height);
        }
        wl_surface_set_opaque_region(out->surface, region);
        if (region) wl_region_destroy(region);
        HWE_INFO("opaque region %s for %s", opaque ? "on" : "off", out->name);
    }
    out->opaque = opaque;
    out->opaque_w = out->width;
    out->opaque_h = out->height;
}

/* A scoped-stopped output belongs to the shell: detach our buffer so the
 * shell's per-output still is visible instead of being covered by the opaque
 * black clear below. Idempotent; the next drawn frame re-attaches a buffer. */
static void output_release(hwe_output_t *out) {
    if (!out || !out->surface || out->released) {
        return;
    }
    if (out->frame_callback) {
        wl_callback_destroy(out->frame_callback);
        out->frame_callback = NULL;
    }
    /* A NULL buffer makes the layer surface present nothing, so the shell's
     * background layer underneath shows through. */
    output_set_opaque(out, false);
    wl_surface_attach(out->surface, NULL, 0, 0);
    wl_surface_commit(out->surface);
    out->frame_ready = 1;
    out->released = 1;
    HWE_INFO("released surface for %s (scoped stop, shell draws)", out->name);
}

void hwe_wayland_render_pending(struct hwe_wayland *wl) {
    hwe_app_t *app;
    hwe_output_t *out;
    bool rendered_transition = false;
    /* One report_swap per mpv instance that drew a playing video this pass. */
    struct hwe_mpv *rendered[32];
    int n_rendered = 0;
    if (!wl) {
        return;
    }
    app = hwe_app_get();
    if (!app || !app->egl) {
        return;
    }
    if (app->preparing) {
        hwe_wayland_flush(wl);
        return;
    }
    /* Keep the last buffer until the outgoing image can cover video startup. */
    if (hwe_mpv_has_video(app->mpv) && hwe_still_transition_waiting(app->transition)) {
        hwe_wayland_flush(wl);
        return;
    }
    {
        int need_frame_cb = (app->still && hwe_still_has_image(app->still) &&
                             hwe_still_needs_frames(app->still)) ||
                            (!app->intro_waiting && app->transition &&
                             hwe_still_has_image(app->transition) &&
                             hwe_still_needs_frames(app->transition));
        for (out = wl->outputs; out; out = out->next) {
            struct wl_callback *cb;
            bool video_drawn = false;
            bool transition_drawn = false;
            /* The drawn still or overlay is not at the end of its fade yet. */
            bool fading = false;
            /* mpv writes opaque video frames, and a still that fades over
             * them keeps the alpha at 1. */
            bool opaque = true;
            /* The video this output shows: its own mpv when it has one,
             * else the shared global video. A scoped stop hides both. */
            struct hwe_mpv *eff = NULL;
            bool eff_paused = false;
            bool want_video = false;
            if (!out->video_off) {
                if (out->mpv && hwe_mpv_has_video(out->mpv)) {
                    eff = out->mpv;
                    eff_paused = out->paused;
                } else if (app->mpv && hwe_mpv_has_video(app->mpv)) {
                    eff = app->mpv;
                    eff_paused = app->paused || out->paused;
                }
            }
            want_video = eff && !eff_paused;
            if (!out->configured || !out->frame_pending || !out->egl_surface) {
                continue;
            }
            /* A scoped stop handed this output back to the shell. Detach our
             * buffer once so the shell's per-output still shows instead of
             * being covered by the opaque black clear below. */
            if (out->video_off) {
                out->frame_pending = 0;
                output_release(out);
                continue;
            }
            if (out->skip_render || !out->frame_ready || output_drm_off(out)) {
                continue;
            }
            out->frame_pending = 0;
            if (app->intro_waiting && app->transition &&
                hwe_still_has_image(app->transition)) {
                hwe_still_render_opaque(app->transition, out);
                opaque = hwe_still_opaque(app->transition);
            } else if (want_video && !hwe_mpv_has_frame(eff)) {
                /* Until mpv has decoded a frame, drawing the video renders
                 * black. Hold the outgoing still, or leave the surface as it
                 * is: a new one stays unmapped over the shell's still. */
                if (app->transition && hwe_still_has_image(app->transition)) {
                    hwe_still_render_opaque(app->transition, out);
                    opaque = hwe_still_opaque(app->transition);
                } else {
                    static time_t last_hold_log;
                    time_t now = time(NULL);
                    if (now != last_hold_log) {
                        int vw = 0, vh = 0;
                        hwe_mpv_video_size(eff, &vw, &vh);
                        last_hold_log = now;
                        HWE_INFO("holding %s for its first frame: frame=%d ready=%d size=%dx%d paused=%d video_off=%d has_video=%d hwdec=%s error=%s path=%s",
                                 out->name, hwe_mpv_has_frame(eff), hwe_mpv_ready(eff), vw, vh,
                                 out->paused, out->video_off, hwe_mpv_has_video(eff), hwe_mpv_hwdec(eff),
                                 hwe_mpv_error(eff), hwe_mpv_path(eff));
                    }
                    out->frame_pending = 1;
                    continue;
                }
            } else if (want_video) {
                hwe_mpv_render_output(eff, out);
                video_drawn = true;
            } else if (app->still && hwe_still_has_image(app->still)) {
                fading = !hwe_still_render_output(app->still, out);
                opaque = !fading && hwe_still_opaque(app->still) && !hwe_still_fades_out(app->still);
            } else if (eff) {
                hwe_mpv_render_output(eff, out);
                video_drawn = true;
            } else if (app->transition && hwe_still_has_image(app->transition)) {
                /* The prepared outgoing still is the renderer's first buffer
                 * while the intro decoder is still producing its first frame. */
                hwe_still_render_opaque(app->transition, out);
                opaque = hwe_still_opaque(app->transition);
            } else if (out->swaps == 0) {
                /* Leave a new surface unmapped until it has content. A black
                 * first buffer would fade in over the shell's still. */
                continue;
            } else {
                hwe_egl_clear_output(app->egl, out, 0.0f, 0.0f, 0.0f, 1.0f);
            }
            if (video_drawn && hwe_still_has_image(app->transition)) {
                fading = !hwe_still_render_overlay(app->transition, out);
                transition_drawn = true;
            }
            out->fading = fading;
            /* Re-read the connector state without the cache. A blank between
             * the check above and this swap would block inside Mesa until the
             * screen returns. */
            out->drm_checked_ms = 0;
            if (output_drm_off(out)) {
                out->frame_pending = 1;
                continue;
            }
            /* Request the callback before the commit that triggers it, then
             * pace on the compositor. While it stops presenting frames, no
             * callback arrives and no swap can block in Mesa. */
            if (need_frame_cb || want_video) {
                if (!out->frame_callback) {
                    cb = wl_surface_frame(out->surface);
                    if (cb) {
                        out->frame_callback = cb;
                        wl_callback_add_listener(cb, &frame_listener, out);
                    }
                }
                out->frame_ready = 0;
            }
            output_set_opaque(out, opaque);
            out->released = 0;
            if (hwe_egl_swap_output(app->egl, out) != 0) {
                out->swap_failures++;
                /* A failed swap cannot deliver the callback that gates the next frame. */
                if (out->frame_callback) wl_callback_destroy(out->frame_callback);
                out->frame_callback = NULL;
                out->frame_ready = 1;
                out->frame_pending = 1;
                continue;
            }
            out->swaps++;
            /* Only a frame that shows the intro on this screen counts: video
             * with no outgoing still left over it, faded out or held. */
            if (video_drawn && (!transition_drawn ||
                                (!fading && hwe_still_fades_out(app->transition) &&
                                 !hwe_still_held(app->transition)))) {
                out->intro_swaps++;
            }
            if (video_drawn && want_video) {
                /* A paused video draws its frozen frame but needs no next
                 * frame, so only a playing instance gets a swap report. */
                bool seen = false;
                for (int i = 0; i < n_rendered; i++) {
                    if (rendered[i] == eff) seen = true;
                }
                if (!seen && n_rendered < 32) rendered[n_rendered++] = eff;
            }
            if (transition_drawn) rendered_transition = true;
        }
        for (int i = 0; i < n_rendered; i++) hwe_mpv_report_swap(rendered[i]);
    }
    if (rendered_transition && hwe_still_has_image(app->transition) &&
        hwe_still_fade_done(app->transition) && hwe_still_fades_out(app->transition)) {
        hwe_egl_make_current(app->egl);
        hwe_still_unload(app->transition);
        /* Outputs can finish at different times, including while video is paused. */
        hwe_wayland_request_render(wl);
    }
    wl_display_flush(wl->display);
}

bool hwe_wayland_has_pending_retry(struct hwe_wayland *wl) {
    hwe_output_t *out;
    for (out = wl ? wl->outputs : NULL; out; out = out->next) {
        if (out->configured && out->egl_surface && out->frame_pending &&
            out->frame_ready && !out->skip_render) {
            return true;
        }
    }
    return false;
}

hwe_output_t *hwe_wayland_outputs(struct hwe_wayland *wl) {
    return wl ? wl->outputs : NULL;
}

hwe_output_t *hwe_wayland_output_by_name(struct hwe_wayland *wl, const char *name) {
    hwe_output_t *out;
    if (!wl || !name || !*name) {
        return NULL;
    }
    for (out = wl->outputs; out; out = out->next) {
        if (strcmp(out->name, name) == 0) {
            return out;
        }
    }
    return NULL;
}

int hwe_wayland_output_count(struct hwe_wayland *wl) {
    return wl ? wl->output_count : 0;
}

void hwe_wayland_mark_intro(struct hwe_wayland *wl) {
    for (hwe_output_t *out = wl ? wl->outputs : NULL; out; out = out->next) out->intro_swaps = 0;
}

void hwe_wayland_outputs_max_size(struct hwe_wayland *wl, int *w, int *h) {
    hwe_output_t *out;
    int mw = 0;
    int mh = 0;
    if (!wl) {
        if (w) {
            *w = 0;
        }
        if (h) {
            *h = 0;
        }
        return;
    }
    for (out = wl->outputs; out; out = out->next) {
        int ow = out->buffer_w;
        int oh = out->buffer_h;
        if (ow > mw) {
            mw = ow;
        }
        if (oh > mh) {
            mh = oh;
        }
    }
    if (w) {
        *w = mw;
    }
    if (h) {
        *h = mh;
    }
}
