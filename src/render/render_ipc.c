#include "render_ipc.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <inttypes.h>
#include <poll.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "yyjson.h"

#include "egl.h"

#include "common_ipc.h"
#include "display_state.h"
#include "feed.h"
#include "json.h"
#include <sys/stat.h>
#include "log.h"
#include "mpv.h"
#include "render.h"

#include "fit.h"
#include "still.h"
#include "strutil.h"
#include "wayland.h"
#include "xdg.h"

#define MAX_CLIENTS HWE_IPC_MAX_CLIENTS
struct hwe_render_ipc {
    hwe_ipc_server_t *srv;
    char path[PATH_MAX];
    struct hwe_ipc_client clients[MAX_CLIENTS];
    int pending_client;
    uint64_t pending_generation;
    char pending_path[4096];
    int64_t pending_deadline_ms;
    char load_error[128];
};

static void client_remove(struct hwe_render_ipc *ipc, int idx) {
    hwe_ipc_client_close(&ipc->clients[idx]);
}

static void client_send(struct hwe_ipc_client *c, const char *line) {
    if (c->fd >= 0) {
        hwe_ipc_client_send(c, line);
    }
}

static void send_ok(struct hwe_ipc_client *c, const char *extra) {
    char line[HWE_IPC_MAX_LINE];
    if (extra && *extra) {
        snprintf(line, sizeof(line), "{\"status\":\"ok\",%s}", extra);
    } else {
        snprintf(line, sizeof(line), "{\"status\":\"ok\"}");
    }
    client_send(c, line);
}

static void send_err(struct hwe_ipc_client *c, const char *msg) {
    char line[1024];
    snprintf(line, sizeof(line), "{\"status\":\"error\",\"message\":\"%s\"}", msg ? msg : "failed");
    client_send(c, line);
}

/* The optional "output" field of a command ("" when absent). */
static const char *output_name(yyjson_val *root) {
    yyjson_val *v = yyjson_obj_get(root, "output");
    return v && yyjson_is_str(v) ? yyjson_get_str(v) : "";
}

/* The output the lock feed draws from, or NULL when it draws the shared
 * global video. */
static hwe_output_t *feed_output(hwe_app_t *app) {
    if (app && app->wl) {
        for (hwe_output_t *out = hwe_wayland_outputs(app->wl); out; out = out->next) {
            if (out->mpv && hwe_mpv_has_video(out->mpv)) {
                return out;
            }
        }
    }
    return NULL;
}

struct hwe_mpv *hwe_app_feed_mpv(void) {
    hwe_app_t *app = hwe_app_get();
    hwe_output_t *out = feed_output(app);
    return out ? out->mpv : (app ? app->mpv : NULL);
}

/* An output's own mpv instance, created lazily on its first video load.
 * Creation is expensive (EGL/CUDA init), so it never happens at startup. */
static int ensure_output_mpv(hwe_app_t *app, hwe_output_t *out) {
    if (!out->mpv) {
        /* mpv_render_context_create needs the GL context current. This runs
         * from the render thread's IPC handler, which does not make it
         * current for every command; a context-less create succeeds but the
         * instance never delivers video params or frames. */
        if (hwe_egl_make_current(app->egl) != 0) {
            return -1;
        }
        out->mpv = hwe_mpv_new(app->wl, true);
        if (!out->mpv) {
            return -1;
        }
    }
    return 0;
}

/* Stop each output's own video. A global load or stop supersedes all
 * per-output media, so their paths clear too. */
static void stop_output_videos(hwe_app_t *app) {
    if (!app || !app->wl) {
        return;
    }
    for (hwe_output_t *out = hwe_wayland_outputs(app->wl); out; out = out->next) {
        if (out->mpv) {
            hwe_mpv_stop(out->mpv);
        }
        out->path[0] = '\0';
        out->kind[0] = '\0';
        out->paused = false;
        out->video_off = false;
    }
}

/* Stop every video: the shared global one and each output's own. */
static void stop_all_video(hwe_app_t *app) {
    if (!app) {
        return;
    }
    hwe_mpv_stop(app->mpv);
    stop_output_videos(app);
}

static void handle_status(struct hwe_render_ipc *ipc, struct hwe_ipc_client *c) {
    hwe_app_t *app = hwe_app_get();
    char *line = NULL;
    char *path = hwe_json_quote(app ? app->current_path : "");
    char *error = hwe_json_quote(*ipc->load_error ? ipc->load_error :
                                app && !*ipc->pending_path && strcmp(app->current_kind, "video") == 0
                                    ? hwe_mpv_error(app->mpv) : "");
    char *hwdec = hwe_json_quote(hwe_mpv_hwdec(app ? app->mpv : NULL));
    bool ready = app && !*ipc->pending_path && !*ipc->load_error &&
                 (strcmp(app->current_kind, "still") == 0 ? hwe_still_has_image(app->still) :
                                                          hwe_mpv_ready(app->mpv));
    char skipped[1024] = "";
    char *skipped_json = NULL;
    /* Per-output media, as a JSON array. "outputs" above stays the output
     * count (existing consumers read it as an integer); the array lives
     * under "per_output". Each entry reports what that output actually
     * shows: its own video, the shared global video, or the global still. */
    char *per_output = NULL;
    if (!path || !error || !hwdec) { free(path); free(error); free(hwdec); return; }
    if (asprintf(&per_output, "[") < 0) {
        free(path);
        free(error);
        free(hwdec);
        return;
    }
    int mw = 0;
    int mh = 0;
    uint64_t swaps = 0;
    uint64_t swap_failures = 0;
    /* The fewest frames any output that is drawn to has swapped since the
     * renderer was last given an intro: what every screen has shown of it. */
    uint64_t presented = 0;
    bool presented_any = false;
    bool any_video = app && app->mpv && hwe_mpv_has_video(app->mpv);
    if (app && app->wl) {
        hwe_wayland_outputs_max_size(app->wl, &mw, &mh);
        hwe_wayland_skipped_list(app->wl, skipped, sizeof(skipped));
        for (hwe_output_t *out = hwe_wayland_outputs(app->wl); out; out = out->next) {
            const char *epath = "";
            const char *ekind = "";
            bool eready = false;
            bool epaused = false;
            bool evideo = false;
            double etime = -1.0;
            char *qname = NULL;
            char *qpath = NULL;
            char *next = NULL;
            swaps += out->swaps;
            swap_failures += out->swap_failures;
            if (!out->skip_render && !out->drm_off) {
                if (!presented_any || out->intro_swaps < presented) presented = out->intro_swaps;
                presented_any = true;
            }
            if (out->video_off) {
                /* A scoped stop hides video here; the global still, if any,
                 * is what this output shows. */
                if (app->still && hwe_still_has_image(app->still)) {
                    epath = app->current_path;
                    ekind = "still";
                    eready = true;
                }
            } else if (out->mpv && hwe_mpv_has_video(out->mpv)) {
                epath = out->path;
                ekind = "video";
                eready = hwe_mpv_ready(out->mpv);
                epaused = out->paused;
                evideo = true;
                etime = hwe_mpv_time_pos(out->mpv);
                any_video = true;
            } else if (app->mpv && hwe_mpv_has_video(app->mpv)) {
                epath = app->current_path;
                ekind = "video";
                eready = hwe_mpv_ready(app->mpv);
                epaused = app->paused || out->paused;
                evideo = true;
                etime = hwe_mpv_time_pos(app->mpv);
            } else if (app->still && hwe_still_has_image(app->still)) {
                epath = app->current_path;
                ekind = "still";
                eready = true;
            }
            qname = hwe_json_quote(out->name);
            qpath = hwe_json_quote(epath);
            if (!qname || !qpath) {
                free(qname);
                free(qpath);
                continue;
            }
            if (asprintf(&next, "%s%s{\"name\":%s,\"path\":%s,\"kind\":\"%s\",\"ready\":%s,"
                         "\"paused\":%s,\"has_video\":%s,\"time_pos\":%.3f,\"swaps\":%" PRIu64 ",\"fit\":\"%s\"}",
                         per_output, strcmp(per_output, "[") == 0 ? "" : ",",
                         qname, qpath, ekind, eready ? "true" : "false",
                         epaused ? "true" : "false", evideo ? "true" : "false",
                         etime, out->swaps, out->fit >= 0 ? hwe_fit_name(out->fit) : "") < 0) {
                free(qname);
                free(qpath);
                break;
            }
            free(qname);
            free(qpath);
            free(per_output);
            per_output = next;
        }
    }
    {
        char *closed = NULL;
        if (asprintf(&closed, "%s]", per_output) >= 0) {
            free(per_output);
            per_output = closed;
        }
    }
    skipped_json = hwe_json_quote(skipped);
    if (!skipped_json) {
        free(path);
        free(error);
        free(hwdec);
        free(per_output);
        return;
    }
    struct hwe_mpv *feed_mpv = hwe_app_feed_mpv();
    if (asprintf(&line,
             "{\"status\":\"ok\",\"path\":%s,\"kind\":\"%s\",\"paused\":%s,\"ready\":%s,\"outputs\":%d,"
             "\"per_output\":%s,"
             "\"max_width\":%d,\"max_height\":%d,\"has_video\":%s,\"has_still\":%s,"
             "\"has_transition\":%s,\"transition_busy\":%s,\"transition_done\":%s,"
             "\"time_pos\":%.3f,\"hwdec\":%s,\"error\":%s,\"skipped\":%s,"
             "\"intro\":%s,\"eof\":%s,\"drm_dpms\":%s,\"swaps\":%" PRIu64 ",\"swap_failures\":%" PRIu64 ","
             "\"presented\":%" PRIu64 "}",
             path, app ? app->current_kind : "",
             app && app->paused ? "true" : "false",
             ready ? "true" : "false",
             app && app->wl ? hwe_wayland_output_count(app->wl) : 0,
             per_output,
             mw, mh, any_video ? "true" : "false",
             app && app->still && hwe_still_has_image(app->still) ? "true" : "false",
             app && app->transition && hwe_still_has_image(app->transition) ? "true" : "false",
             app && app->transition && hwe_still_busy(app->transition) ? "true" : "false",
             app && app->transition && hwe_still_fade_done(app->transition) ? "true" : "false",
             feed_mpv ? hwe_mpv_time_pos(feed_mpv) : -1.0,
             hwdec, error, skipped_json,
             app && app->intro ? "true" : "false",
              feed_mpv && hwe_mpv_eof(feed_mpv) ? "true" : "false",
              hwe_drm_dpms_enabled() ? "true" : "false", swaps, swap_failures,
              presented) >= 0)
        client_send(c, line);
    free(line);
    free(path);
    free(error);
    free(hwdec);
    free(skipped_json);
    free(per_output);
}

static void pending_reply(struct hwe_render_ipc *ipc, int ok, const char *message) {
    if (ipc->pending_client >= 0 && ipc->clients[ipc->pending_client].fd >= 0 &&
        ipc->clients[ipc->pending_client].generation == ipc->pending_generation) {
        if (ok) {
            send_ok(&ipc->clients[ipc->pending_client], NULL);
        } else {
            send_err(&ipc->clients[ipc->pending_client], message);
        }
    }
    ipc->pending_client = -1;
    ipc->pending_path[0] = '\0';
    ipc->pending_deadline_ms = 0;
}

static void stop_feed_only(hwe_app_t *app) {
    if (app && app->feeding) {
        hwe_feed_stop(app->feed);
        app->feeding = false;
        /* Mute-all policy: the video stays muted when the feed releases it. */
        hwe_mpv_set_muted(hwe_app_feed_mpv(), true);
    }
}

static void stop_feed(hwe_app_t *app) {
    if (app && app->feeding) {
        stop_feed_only(app);
        hwe_output_t *fout = feed_output(app);
        struct hwe_mpv *m = fout ? fout->mpv : app->mpv;
        hwe_mpv_set_paused(m, fout ? fout->paused : app->paused);
        hwe_app_request_render();
    }
}

static void start_feed(hwe_app_t *app) {
    if (app && app->feed) {
        hwe_output_t *fout = feed_output(app);
        struct hwe_mpv *m = fout ? fout->mpv : app->mpv;
        hwe_still_unload(app->transition);
        hwe_feed_start(app->feed);
        app->feeding = true;
        if (fout) {
            fout->paused = false;
        } else {
            app->paused = false;
        }
        hwe_mpv_set_muted(m, true);
        hwe_mpv_set_paused(m, !hwe_feed_has_clients(app->feed));
    }
}

static void pause_playback(hwe_app_t *app) {
    if (app) {
        app->paused = true;
        stop_feed(app);
        hwe_mpv_set_paused(app->mpv, true);
        /* A global pause pauses every output's video too. */
        if (app->wl) {
            for (hwe_output_t *out = hwe_wayland_outputs(app->wl); out; out = out->next) {
                out->paused = true;
                if (out->mpv) {
                    hwe_mpv_set_paused(out->mpv, true);
                }
            }
        }
    }
}

/* Pause or resume one output. A global video showing on that output honours
 * the per-output flag in the render loop (app->paused || out->paused). */
static bool scope_pause(hwe_app_t *app, const char *output, bool paused) {
    hwe_output_t *out = app && app->wl ? hwe_wayland_output_by_name(app->wl, output) : NULL;
    if (!out) {
        return false;
    }
    out->paused = paused;
    if (out->mpv) {
        hwe_mpv_set_paused(out->mpv, paused);
    }
    hwe_app_request_render();
    return true;
}

static void handle_load(struct hwe_render_ipc *ipc, struct hwe_ipc_client *c, yyjson_val *root) {
    hwe_app_t *app = hwe_app_get();
    yyjson_val *vpath;
    yyjson_val *vkind;
    const char *path;
    const char *kind;
    if (!app) {
        send_err(c, "no app");
        return;
    }
    vpath = yyjson_obj_get(root, "path");
    vkind = yyjson_obj_get(root, "kind");
    path = vpath && yyjson_is_str(vpath) ? yyjson_get_str(vpath) : "";
    kind = vkind && yyjson_is_str(vkind) ? yyjson_get_str(vkind) : "";
    /* Optional "output": absent means all outputs (the old single-video
     * behaviour); present means only that output plays this video. */
    const char *output = output_name(root);
    /* Optional "fit": how the video is fitted on that output. Absent keeps
     * each renderer's old behaviour. */
    yyjson_val *vfit = yyjson_obj_get(root, "fit");
    int fit = vfit && yyjson_is_str(vfit) ? hwe_fit_parse(yyjson_get_str(vfit)) : -1;
    if (vfit && fit < 0) {
        send_err(c, "Unknown fit");
        return;
    }
    hwe_output_t *out = NULL;
    if (*output) {
        out = hwe_wayland_output_by_name(app->wl, output);
        if (!out) {
            send_err(c, "unknown output");
            return;
        }
    }
    struct stat st;
    if (!hwe_json_path(vpath) || path[0] != '/' || stat(path, &st) != 0 ||
        !S_ISREG(st.st_mode) || access(path, R_OK) != 0) {
        send_err(c, "Invalid local media path");
        return;
    }
    if (out && fit >= 0) out->fit = fit;
    if (strcmp(kind, "video") == 0) {
        yyjson_val *vonce = yyjson_obj_get(root, "once");
        yyjson_val *vmute = yyjson_obj_get(root, "mute");
        yyjson_val *vfrom = yyjson_obj_get(root, "from");
        const char *from = vfrom && yyjson_is_str(vfrom) ? yyjson_get_str(vfrom) : "";
        bool once = yyjson_is_bool(vonce) && yyjson_get_bool(vonce);
        bool mute = yyjson_is_bool(vmute) && yyjson_get_bool(vmute);
        bool prepare = yyjson_get_bool(yyjson_obj_get(root, "prepare"));
        /* Intros and prepared frames are global: they play on every output. */
        if (out && (once || prepare)) {
            send_err(c, "intro/prepare loads are global, no output");
            return;
        }
        struct hwe_mpv *m;
        if (out) {
            if (ensure_output_mpv(app, out) != 0) {
                send_err(c, "video load failed");
                return;
            }
            m = out->mpv;
        } else {
            m = app->mpv;
        }
        if (vfrom && (!hwe_json_path(vfrom) || from[0] != '/' || stat(from, &st) != 0 ||
                      !S_ISREG(st.st_mode) || access(from, R_OK) != 0)) {
            HWE_WARN("Transition image is not a readable local file");
            from = "";
        }
        if (hwe_mpv_load(m, path, !once && !prepare) != 0) {
            send_err(c, "video load failed");
            return;
        }
        if (m && fit >= 0) hwe_mpv_set_fit(m, fit);
        if (!out && !prepare) {
            /* A global video supersedes every output's own video, except
             * while preparing an intro offscreen (its load must not blank
             * outputs that keep their own video under the held frame).
             * Only once the new video is known to load, so a rejected load
             * leaves the previous media playing. */
            stop_output_videos(app);
        }
        if (once) hwe_wayland_mark_intro(app->wl);
        ipc->load_error[0] = '\0';
        /* HWE backgrounds are wallpapers: muted, always (Devi 2026-12-07).
         * The "mute" flag is accepted for compat and ignored. */
        (void)mute;
        hwe_mpv_set_muted(m, true);
        if (out) {
            /* Per-output loads skip the global transition/still machinery:
             * the fade is a shared still overlay, and other outputs may
             * still be showing the global still. */
            out->paused = false;
            out->video_off = false;
            hwe_mpv_set_paused(m, false);
            snprintf(out->path, sizeof(out->path), "%s", path);
            snprintf(out->kind, sizeof(out->kind), "video");
            hwe_app_request_render();
            send_ok(c, NULL);
            return;
        }
        app->preparing = prepare;
        if (prepare) {
            app->paused = true;
            hwe_mpv_set_paused(app->mpv, true);
        } else if (once) {
            app->paused = false;
            hwe_mpv_set_paused(app->mpv, false);
        }
        app->intro = once;
        app->intro_waiting = once && *from;
        /* A still that was just on screen fades out over the incoming video,
         * so a background switch to a video keeps its transition. */
        if (*from && !app->feeding && app->fade_ms > 0 && app->transition) {
            int max_w = 0;
            int max_h = 0;
            hwe_still_unload(app->transition);
            hwe_wayland_outputs_max_size(app->wl, &max_w, &max_h);
            if (hwe_still_start(app->transition, from, max_w > 0 ? max_w : 4096,
                                max_h > 0 ? max_h : 4096) == 0) {
                hwe_still_set_fade_out(app->transition, app->fade_ms);
                /* The shell's identical still covers the renderer until hwed
                 * releases it, so the fade waits for transition-start. */
                hwe_still_set_held(app->transition, yyjson_get_bool(yyjson_obj_get(root, "hold")));
                HWE_INFO("transition from %s", from);
            }
        } else if (app->transition) {
            hwe_still_unload(app->transition);
        }
        hwe_still_unload(app->still);
        pending_reply(ipc, 0, "load superseded");
        if (!once && !prepare) {
            hwe_mpv_set_paused(app->mpv, app->paused);
        }
        snprintf(app->current_path, sizeof(app->current_path), "%s", path);
        snprintf(app->current_kind, sizeof(app->current_kind), "video");
        send_ok(c, NULL);
        return;
    }
    if (strcmp(kind, "still") == 0) {
        /* Stills stay global: the still renderer is shared, only video goes
         * per-output. A caller that wants a still on one output stops that
         * output's video instead (hwe stop <output>). */
        if (out) {
            send_err(c, "still loads are global, no output");
            return;
        }
        app->preparing = false;
        int max_w = 0;
        int max_h = 0;
        hwe_wayland_outputs_max_size(app->wl, &max_w, &max_h);
        if (hwe_still_start(app->still, path, max_w > 0 ? max_w : 4096,
                            max_h > 0 ? max_h : 4096) != 0) {
            send_err(c, "still load failed");
            return;
        }
        pending_reply(ipc, 0, "load superseded");
        ipc->load_error[0] = '\0';
        bool async = yyjson_get_bool(yyjson_obj_get(root, "async"));
        ipc->pending_client = async ? -1 : (int)(c - ipc->clients);
        ipc->pending_generation = c->generation;
        snprintf(ipc->pending_path, sizeof(ipc->pending_path), "%s", path);
        ipc->pending_deadline_ms = hwe_ipc_now_ms() + (async ? HWE_STILL_TIMEOUT_MS : 4000);
        if (async) send_ok(c, NULL);
        return;
    }
    send_err(c, "unknown kind");
}

static void handle_intro_finish(struct hwe_ipc_client *c, yyjson_val *root) {
    hwe_app_t *app = hwe_app_get();
    yyjson_val *vpath = yyjson_obj_get(root, "path");
    yyjson_val *vms = yyjson_obj_get(root, "ms");
    const char *path = vpath && yyjson_is_str(vpath) ? yyjson_get_str(vpath) : "";
    struct stat st;
    int max_w = 0;
    int max_h = 0;
    int ms;
    if (!app || !app->intro || !app->transition) {
        send_err(c, "no intro");
        return;
    }
    if (!hwe_json_path(vpath) || path[0] != '/' || stat(path, &st) != 0 ||
        !S_ISREG(st.st_mode) || access(path, R_OK) != 0) {
        send_err(c, "Invalid transition path");
        return;
    }
    if (!vms || !yyjson_is_int(vms) || yyjson_get_sint(vms) < 0 ||
        yyjson_get_sint(vms) > 2000) {
        send_err(c, "Fade must be an integer from 0 to 2000");
        return;
    }
    ms = (int)yyjson_get_sint(vms);
    hwe_wayland_outputs_max_size(app->wl, &max_w, &max_h);
    hwe_still_unload(app->transition);
    if (hwe_still_start(app->transition, path, max_w > 0 ? max_w : 4096,
                        max_h > 0 ? max_h : 4096) != 0) {
        send_err(c, "transition load failed");
        return;
    }
    hwe_still_set_fade_in(app->transition, ms);
    HWE_INFO("intro transition to %s", path);
    send_ok(c, NULL);
}

static void handle_command(void *context, struct hwe_ipc_client *c, const char *line) {
    struct hwe_render_ipc *ipc = context;
    hwe_app_t *app = hwe_app_get();
    yyjson_doc *doc;
    yyjson_val *root;
    yyjson_val *vcmd;
    const char *cmd;
    (void)ipc;
    doc = yyjson_read(line, strlen(line), 0);
    if (!doc || !yyjson_is_obj(yyjson_doc_get_root(doc))) {
        send_err(c, "bad json");
        yyjson_doc_free(doc);
        return;
    }
    root = yyjson_doc_get_root(doc);
    vcmd = root ? yyjson_obj_get(root, "cmd") : NULL;
    cmd = vcmd && yyjson_is_str(vcmd) ? yyjson_get_str(vcmd) : "";
    if (strcmp(cmd, "hello") == 0) {
        send_ok(c, "\"version\":1");
    } else if (strcmp(cmd, "load") == 0) {
        handle_load(ipc, c, root);
    } else if (strcmp(cmd, "snapshot") == 0) {
        yyjson_val *vpath = yyjson_obj_get(root, "path");
        const char *path = yyjson_get_str(vpath);
        const char *output = output_name(root);
        int w = 0, h = 0;
        struct hwe_mpv *m = app ? app->mpv : NULL;
        if (*output) {
            hwe_output_t *out = app && app->wl ? hwe_wayland_output_by_name(app->wl, output) : NULL;
            if (!out) {
                send_err(c, "unknown output");
            } else if (out->mpv && hwe_mpv_has_video(out->mpv)) {
                m = out->mpv;
                hwe_output_buffer_size(out, &w, &h);
                if (app && !app->preparing && !app->feeding && hwe_mpv_ready(m) &&
                    hwe_json_path(vpath) && path[0] == '/') {
                    if (hwe_mpv_snapshot(m, path, w, h) == 0) send_ok(c, NULL);
                    else send_err(c, "snapshot failed");
                } else send_err(c, "no exposed video frame");
            } else if (app && app->mpv && hwe_mpv_has_video(app->mpv)) {
                /* This output shows the shared global video. */
                m = app->mpv;
                hwe_output_buffer_size(out, &w, &h);
                if (!app->preparing && !app->feeding && hwe_mpv_ready(m) &&
                    !hwe_still_has_image(app->still) && !hwe_still_has_image(app->transition) &&
                    hwe_json_path(vpath) && path[0] == '/') {
                    if (hwe_mpv_snapshot(m, path, w, h) == 0) send_ok(c, NULL);
                    else send_err(c, "snapshot failed");
                } else send_err(c, "no exposed video frame");
            } else send_err(c, "no exposed video frame");
        } else if (app && !app->preparing && !app->feeding && hwe_mpv_ready(m) &&
            !hwe_still_has_image(app->still) && !hwe_still_has_image(app->transition) &&
            hwe_json_path(vpath) && path[0] == '/') {
            hwe_wayland_outputs_max_size(app->wl, &w, &h);
            if (hwe_mpv_snapshot(m, path, w, h) == 0) send_ok(c, NULL);
            else send_err(c, "snapshot failed");
        } else send_err(c, "no exposed video frame");
    } else if (strcmp(cmd, "intro-finish") == 0) {
        handle_intro_finish(c, root);
    } else if (strcmp(cmd, "intro-start") == 0 || strcmp(cmd, "intro-hold") == 0) {
        /* intro-hold shows the prepared first frame and stays paused; a later
         * intro-start plays on from it. */
        bool hold = strcmp(cmd, "intro-hold") == 0;
        if (app && strcmp(app->current_kind, "video") == 0 && (app->preparing || (app->intro && app->paused && !hold))) {
            app->preparing = false;
            app->intro = true;
            app->paused = hold;
            hwe_mpv_set_paused(app->mpv, hold);
            hwe_wayland_mark_intro(app->wl);
            hwe_app_request_render();
            send_ok(c, NULL);
        } else send_err(c, "no prepared intro");
    } else if (strcmp(cmd, "intro-show") == 0) {
        if (app && app->intro && hwe_still_has_image(app->transition)) {
            app->intro_waiting = false;
            hwe_app_request_render();
            send_ok(c, NULL);
        } else {
            send_err(c, "intro is not prepared");
        }
    } else if (strcmp(cmd, "transition-start") == 0) {
        if (app && app->transition) {
            hwe_still_set_held(app->transition, false);
            hwe_app_request_render();
        }
        send_ok(c, NULL);
    } else if (strcmp(cmd, "pause") == 0) {
        const char *output = output_name(root);
        if (*output) {
            if (!scope_pause(app, output, true)) send_err(c, "unknown output");
            else send_ok(c, NULL);
        } else {
            pause_playback(app);
            send_ok(c, NULL);
        }
    } else if (strcmp(cmd, "resume") == 0) {
        const char *output = output_name(root);
        if (*output) {
            if (!scope_pause(app, output, false)) send_err(c, "unknown output");
            else send_ok(c, NULL);
        } else if (app) {
            app->paused = false;
            hwe_mpv_set_paused(app->mpv, false);
            if (app->wl) {
                for (hwe_output_t *out = hwe_wayland_outputs(app->wl); out; out = out->next) {
                    out->paused = false;
                    if (out->mpv) {
                        hwe_mpv_set_paused(out->mpv, false);
                    }
                }
            }
            hwe_app_request_render();
            send_ok(c, NULL);
        } else {
            send_ok(c, NULL);
        }
    } else if (strcmp(cmd, "feed") == 0) {
        start_feed(app);
        send_ok(c, NULL);
    } else if (strcmp(cmd, "feed-stop") == 0) {
        stop_feed(app);
        send_ok(c, NULL);
    } else if (strcmp(cmd, "stop") == 0 || strcmp(cmd, "park") == 0) {
        const char *output = output_name(root);
        bool scoped = *output && strcmp(cmd, "stop") == 0;
        if (scoped) {
            /* Scoped stop: this output's video ends, and the global video
             * does not show here either (video_off). Wallcraft unsuspends
             * and draws its own still on the output. */
            hwe_output_t *out = app && app->wl ? hwe_wayland_output_by_name(app->wl, output) : NULL;
            if (!out) {
                send_err(c, "unknown output");
            } else {
                if (out->mpv) {
                    hwe_mpv_stop(out->mpv);
                }
                out->path[0] = '\0';
                out->kind[0] = '\0';
                out->paused = false;
                out->video_off = true;
                hwe_app_request_render();
                send_ok(c, NULL);
            }
        } else if (app) {
            stop_feed_only(app);
            stop_all_video(app);
            hwe_still_unload(app->transition);
            hwe_still_unload(app->still);
            app->current_path[0] = '\0';
            app->current_kind[0] = '\0';
            app->intro = false;
            app->intro_waiting = false;
            app->preparing = strcmp(cmd, "park") == 0;
            hwe_app_request_render();
        }
        if (!scoped) {
            pending_reply(ipc, 0, "load cancelled");
            ipc->load_error[0] = '\0';
            send_ok(c, NULL);
        }
    } else if (strcmp(cmd, "cancel-load") == 0) {
        if (app && *ipc->pending_path) {
            hwe_still_cancel(app->still);
            pending_reply(ipc, 0, "load cancelled");
        }
        send_ok(c, NULL);
    } else if (strcmp(cmd, "status") == 0) {
        handle_status(ipc, c);
    } else if (strcmp(cmd, "skip") == 0) {
        yyjson_val *outputs = yyjson_obj_get(root, "outputs");
        char names[1024] = "";
        if (yyjson_is_arr(outputs)) {
            size_t idx, imax;
            yyjson_val *item;
            size_t used = 0;
            yyjson_arr_foreach(outputs, idx, imax, item) {
                if (!yyjson_is_str(item)) continue;
                used += (size_t)snprintf(names + used, sizeof(names) - used, "%s%s",
                                         used ? "," : "", yyjson_get_str(item));
                if (used >= sizeof(names)) {
                    names[sizeof(names) - 1] = '\0';
                    break;
                }
            }
        }
        if (app && app->wl) {
            hwe_wayland_set_skipped(app->wl, names);
        }
        send_ok(c, NULL);
    } else if (strcmp(cmd, "fade") == 0) {
        yyjson_val *vms = yyjson_obj_get(root, "ms");
        if (app && vms && yyjson_is_int(vms) && yyjson_get_sint(vms) >= 0 &&
            yyjson_get_sint(vms) <= 2000) {
            app->fade_ms = (int)yyjson_get_num(vms);
            hwe_still_set_fade_ms(app->still, app->fade_ms);
        } else {
            send_err(c, "Fade must be an integer from 0 to 2000");
            yyjson_doc_free(doc);
            return;
        }
        send_ok(c, NULL);
    } else {
        send_err(c, "unknown cmd");
    }
    yyjson_doc_free(doc);
}

struct hwe_render_ipc *hwe_render_ipc_new(const char *socket_path) {
    struct hwe_render_ipc *ipc;
    char dir[PATH_MAX];
    char *slash;
    int i;
    if (!socket_path) {
        return NULL;
    }
    snprintf(dir, sizeof(dir), "%s", socket_path);
    slash = strrchr(dir, '/');
    if (slash) {
        *slash = '\0';
        hwe_mkdir_p(dir);
    }
    ipc = calloc(1, sizeof(*ipc));
    if (!ipc) {
        return NULL;
    }
    ipc->srv = hwe_ipc_server_new(socket_path);
    if (!ipc->srv) {
        free(ipc);
        return NULL;
    }
    snprintf(ipc->path, sizeof(ipc->path), "%s", socket_path);
    for (i = 0; i < MAX_CLIENTS; i++) {
        ipc->clients[i].fd = -1;
    }
    ipc->pending_client = -1;
    fcntl(hwe_ipc_server_fd(ipc->srv), F_SETFL, O_NONBLOCK);
    return ipc;
}

void hwe_render_ipc_free(struct hwe_render_ipc *ipc) {
    int i;
    if (!ipc) {
        return;
    }
    for (i = 0; i < MAX_CLIENTS; i++) {
        client_remove(ipc, i);
    }
    hwe_ipc_server_free(ipc->srv);
    free(ipc);
}

int hwe_render_ipc_fd(struct hwe_render_ipc *ipc) {
    return ipc ? hwe_ipc_server_fd(ipc->srv) : -1;
}

int hwe_render_ipc_pollfds(struct hwe_render_ipc *ipc, struct pollfd *fds) {
    int n = 0;
    for (int i = 0; ipc && i < MAX_CLIENTS; i++) {
        if (ipc->clients[i].fd >= 0)
            fds[n++] = (struct pollfd){.fd = ipc->clients[i].fd, .events = hwe_ipc_client_events(&ipc->clients[i])};
    }
    return n;
}

void hwe_render_ipc_accept(struct hwe_render_ipc *ipc) {
    int fd;
    int i;
    if (!ipc) {
        return;
    }
    while ((fd = hwe_ipc_server_accept(ipc->srv)) >= 0) {
        for (i = 0; i < MAX_CLIENTS; i++) {
            if (ipc->clients[i].fd < 0) {
                hwe_ipc_client_open(&ipc->clients[i], fd);
                break;
            }
        }
        if (i == MAX_CLIENTS) {
            close(fd);
        }
    }
}

void hwe_render_ipc_poll_clients(struct hwe_render_ipc *ipc) {
    if (!ipc) return;
    int64_t now = hwe_ipc_now_ms();
    for (int i = 0; i < MAX_CLIENTS; i++) {
        hwe_ipc_client_poll(&ipc->clients[i], now, handle_command, ipc);
    }
}

/* Poll the asynchronous still decode. A finished frame is uploaded here, on
 * the thread that owns the GL context. */
void hwe_render_ipc_poll_still(struct hwe_render_ipc *ipc) {
    hwe_app_t *app = hwe_app_get();
    int rc;
    if (!ipc || !app || !app->still) {
        return;
    }
    if (!hwe_still_busy(app->still) && !*ipc->pending_path) {
        return;
    }
    if (ipc->pending_deadline_ms && hwe_ipc_now_ms() >= ipc->pending_deadline_ms) {
        hwe_still_cancel(app->still);
        snprintf(ipc->load_error, sizeof(ipc->load_error), "Still decode timed out");
        pending_reply(ipc, 0, ipc->load_error);
    }
    rc = hwe_still_poll(app->still);
    if (rc == 0) {
        return;
    }
    if (rc > 0) {
        stop_feed(app);
        /* A global still replaces every video, per-output ones included. */
        stop_all_video(app);
        hwe_still_unload(app->transition);
        snprintf(app->current_path, sizeof(app->current_path), "%s", ipc->pending_path);
        snprintf(app->current_kind, sizeof(app->current_kind), "still");
        app->intro = false;
        app->intro_waiting = false;
        pending_reply(ipc, 1, NULL);
    } else {
        snprintf(ipc->load_error, sizeof(ipc->load_error), "Still decode failed");
        pending_reply(ipc, 0, "still load failed");
    }
}

/* Re-decode the current still when the outputs grew. The texture was cut for
 * the previous output size, and a larger output needs the extra detail. */
bool hwe_render_ipc_reload_still(struct hwe_render_ipc *ipc) {
    hwe_app_t *app = hwe_app_get();
    int max_w = 0;
    int max_h = 0;
    int old_w = 0;
    int old_h = 0;
    if (!ipc || !app || !app->still) {
        return true;
    }
    if (hwe_still_busy(app->still)) return false;
    if (!hwe_still_has_image(app->still)) return true;
    hwe_wayland_outputs_max_size(app->wl, &max_w, &max_h);
    hwe_still_decoded_max(app->still, &old_w, &old_h);
    if (max_w <= 0 || max_h <= 0 || (max_w <= old_w && max_h <= old_h)) {
        return true;
    }
    if (hwe_still_start(app->still, hwe_still_path(app->still), max_w, max_h) != 0) {
        return false;
    }
    ipc->pending_client = -1;
    snprintf(ipc->pending_path, sizeof(ipc->pending_path), "%s", hwe_still_path(app->still));
    ipc->pending_deadline_ms = hwe_ipc_now_ms() + HWE_STILL_TIMEOUT_MS;
    return true;
}
