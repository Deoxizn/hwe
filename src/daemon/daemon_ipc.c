#include "daemon_ipc.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "yyjson.h"

#include "common_ipc.h"
#include "daemon.h"
#include "display_state.h"
#include "hypr.h"
#include "log.h"
#include "policy.h"
#include "power.h"
#include "hwe_spawn.h"
#include "strutil.h"
#include "supervisor.h"
#include "transcode.h"
#include "watch.h"
#include "json.h"
#include "xdg.h"

#define MAX_CLIENTS HWE_IPC_MAX_CLIENTS
struct hwed_ipc {
    hwe_ipc_server_t *srv;
    char path[PATH_MAX];
    struct hwe_ipc_client clients[MAX_CLIENTS];
};

static void client_remove(struct hwed_ipc *ipc, int idx) {
    hwe_ipc_client_close(&ipc->clients[idx]);
}

static void send_ok(struct hwe_ipc_client *c, const char *extra) {
    char line[HWE_IPC_MAX_LINE];
    if (extra && *extra) {
        snprintf(line, sizeof(line), "{\"status\":\"ok\",%s}", extra);
    } else {
        snprintf(line, sizeof(line), "{\"status\":\"ok\"}");
    }
    hwe_ipc_client_send(c, line);
}

static void send_err(struct hwe_ipc_client *c, const char *msg) {
    char line[1024];
    snprintf(line, sizeof(line), "{\"status\":\"error\",\"message\":\"%s\"}", msg ? msg : "failed");
    hwe_ipc_client_send(c, line);
}

static void handle_status(struct hwe_ipc_client *c) {
    hwed_app_t *app = hwed_app_get();
    hwed_app_refresh_monitors_if_idle();
    char *line = NULL;
    char *source = hwe_json_quote(app->source_path);
    char *loaded = hwe_json_quote(app->loaded_path);
    char *failed = hwe_json_quote(*app->fail_path ? app->fail_path : app->poster_fail_path);
    /* Per-output media driven over IPC, as a JSON array. */
    char *output_media = NULL;
    /* Live per-output readiness from the renderer, so "loaded but not
     * drawing" is visible instead of silent: a pending entry reports
     * ready=false with the last time_pos/swaps the renderer saw. Falls
     * back to the daemon's table when the renderer cannot be asked. */
    char render_reply[8192] = "";
    yyjson_doc *render_doc = NULL;
    yyjson_val *render_per_output = NULL;
    if (!source || !loaded || !failed) goto done;
    if (app->supervisor && hwed_render_is_alive(app->supervisor) &&
        hwed_supervisor_send(app->supervisor, "{\"cmd\":\"status\"}", render_reply,
                             sizeof(render_reply)) == 0) {
        render_doc = yyjson_read(render_reply, strlen(render_reply), 0);
        if (render_doc) {
            render_per_output = yyjson_obj_get(yyjson_doc_get_root(render_doc), "per_output");
        }
    }
    if (asprintf(&output_media, "[") < 0) goto done;
    for (int i = 0; i < app->output_media_count; i++) {
        char *qname = hwe_json_quote(app->output_media[i].name);
        char *qpath = hwe_json_quote(app->output_media[i].path);
        char *next = NULL;
        bool ready = app->output_media[i].ready;
        double time_pos = app->output_media[i].time_pos;
        uint64_t swaps = app->output_media[i].swaps;
        if (!qname || !qpath) {
            free(qname);
            free(qpath);
            continue;
        }
        if (yyjson_is_arr(render_per_output)) {
            size_t idx;
            size_t max;
            yyjson_val *item;
            yyjson_arr_foreach(render_per_output, idx, max, item) {
                if (yyjson_equals_str(yyjson_obj_get(item, "name"), app->output_media[i].name)) {
                    yyjson_val *time_val = yyjson_obj_get(item, "time_pos");
                    yyjson_val *swaps_val = yyjson_obj_get(item, "swaps");
                    ready = yyjson_get_bool(yyjson_obj_get(item, "ready"));
                    if (yyjson_is_num(time_val)) {
                        time_pos = yyjson_get_num(time_val);
                    }
                    if (yyjson_is_num(swaps_val)) {
                        swaps = (uint64_t)yyjson_get_num(swaps_val);
                    }
                    break;
                }
            }
        }
        if (asprintf(&next, "%s%s{\"output\":%s,\"path\":%s,\"kind\":\"%s\","
                     "\"fit\":\"%s\",\"pending\":%s,\"ready\":%s,\"time_pos\":%.3f,\"swaps\":%" PRIu64 "}",
                     output_media, strcmp(output_media, "[") == 0 ? "" : ",",
                     qname, qpath, app->output_media[i].kind,
                     app->output_media[i].fit,
                     app->output_media[i].pending ? "true" : "false",
                     ready ? "true" : "false", time_pos, swaps) < 0) {
            free(qname);
            free(qpath);
            break;
        }
        free(qname);
        free(qpath);
        free(output_media);
        output_media = next;
    }
    {
        char *closed = NULL;
        if (asprintf(&closed, "%s]", output_media) >= 0) {
            free(output_media);
            output_media = closed;
        }
    }
    if (asprintf(&line,
             "{\"status\":\"ok\",\"source_path\":%s,\"source_kind\":\"%s\","
             "\"loaded_path\":%s,\"loaded_kind\":\"%s\","
             "\"output_media\":%s,"
             "\"job_running\":%s,\"failed_path\":%s,\"media_ready\":%s,\"engine\":\"%s\","
             "\"paused\":%s,\"reason\":\"%s\",\"always_animate\":%s,\"manual_pause\":%s,\"idle_pause\":%s,"
             "\"fullscreen\":%s,\"window_visible\":%s,\"monitors_off\":%s,\"monitor_count\":%d,"
             "\"on_battery\":%s,\"locked\":%s,\"render_alive\":%s,"
             "\"intro\":%s,\"intro_result\":\"%s\",\"drm_dpms\":%s}",
             source, app->source_kind, loaded, app->loaded_kind,
             output_media,
              app->job ? "true" : "false", failed, app->media_ready ? "true" : "false",
             hwed_app_engine(),
             app->policy && hwed_policy_should_pause(app->policy) ? "true" : "false",
             app->policy ? hwed_policy_reason(app->policy) : "",
             app->always_animate ? "true" : "false",
             app->policy && hwed_policy_manual_pause(app->policy) ? "true" : "false",
             app->policy && hwed_policy_idle_pause(app->policy) ? "true" : "false",
             app->hypr && hwed_hypr_any_fullscreen(app->hypr) ? "true" : "false",
             app->hypr && hwed_hypr_any_window_visible(app->hypr) ? "true" : "false",
             app->hypr && hwed_hypr_all_monitors_off(app->hypr) ? "true" : "false",
             app->hypr ? hwed_hypr_monitor_count(app->hypr) : 0,
             app->power && hwed_power_on_battery(app->power) ? "true" : "false",
             (app->power && hwed_power_locked(app->power)) ||
                     (app->hypr && hwed_hypr_locked(app->hypr))
                 ? "true"
                 : "false",
             app->supervisor && hwed_render_is_alive(app->supervisor) ? "true" : "false",
             hwed_app_intro_active() ? "true" : "false",
              hwed_app_intro_result(), hwe_drm_dpms_enabled() ? "true" : "false") >= 0)
        hwe_ipc_client_send(c, line);
done:
    if (render_doc) {
        yyjson_doc_free(render_doc);
    }
    free(line);
    free(source);
    free(loaded);
    free(failed);
    free(output_media);
}

static void handle_config(struct hwe_ipc_client *c) {
    hwed_app_t *app = hwed_app_get();
    char *blocklist = NULL;
    char *line = NULL;
    int i;
    if (asprintf(&blocklist, "[") < 0) {
        return;
    }
    for (i = 0; i < app->config.blocklist_count; i++) {
        char *quoted = hwe_json_quote(app->config.blocklist[i]);
        char *next = NULL;
        if (!quoted || asprintf(&next, "%s%s%s", blocklist, i ? "," : "", quoted) < 0) {
            free(quoted);
            free(blocklist);
            free(next);
            return;
        }
        free(quoted);
        free(blocklist);
        blocklist = next;
    }
    {
        char *closed = NULL;
        if (asprintf(&closed, "%s]", blocklist) >= 0) {
            free(blocklist);
            blocklist = closed;
        }
    }
    if (asprintf(&line,
                 "{\"status\":\"ok\",\"pause_fullscreen\":%s,\"pause_occupied_workspace\":%s,"
                 "\"battery_poster\":%s,\"battery_mode\":\"%s\","
                 "\"gif_fps\":%d,\"gif_crf\":%d,"
                 "\"max_width\":%d,\"max_height\":%d,\"cache_max_mb\":%d,"
                 "\"fade_ms\":%d,\"blocklist_count\":%d,\"blocklist\":%s}",
                 app->config.pause_fullscreen ? "true" : "false",
                 app->config.pause_occupied_workspace ? "true" : "false",
                 app->config.battery_poster ? "true" : "false", app->config.battery_mode,
                 app->config.gif_fps,
                 app->config.gif_crf, app->config.transcode_max_width,
                 app->config.transcode_max_height, app->config.cache_max_mb,
                 app->config.fade_ms, app->config.blocklist_count, blocklist) >= 0) {
        hwe_ipc_client_send(c, line);
    }
    free(line);
    free(blocklist);
}

static void handle_set(struct hwe_ipc_client *c, yyjson_val *root) {
    yyjson_val *v = yyjson_obj_get(root, "path");
    yyjson_val *vout = yyjson_obj_get(root, "output");
    const char *path = v && yyjson_is_str(v) ? yyjson_get_str(v) : "";
    const char *output = vout && yyjson_is_str(vout) ? yyjson_get_str(vout) : "";
    yyjson_val *vfit = yyjson_obj_get(root, "fit");
    const char *fit = vfit && yyjson_is_str(vfit) ? yyjson_get_str(vfit) : "";
    if (!hwe_json_path(v)) {
        send_err(c, "Invalid path");
        return;
    }
    if (output && *output) {
        /* Per-output set: Wallcraft driving one output's video. The symlink
         * (the all-outputs source) is untouched. A still clears that
         * output's video instead; GIFs are not supported per output. */
        hwe_media_kind_t kind = hwe_kind_from_path(path);
        if (kind == HWE_KIND_UNKNOWN) {
            send_err(c, "Unknown media kind");
            return;
        }
        if (kind == HWE_KIND_GIF) {
            send_err(c, "GIF is not supported per output");
            return;
        }
        if (kind == HWE_KIND_STILL) {
            if (hwed_app_clear_output_media(output) != 0) {
                send_err(c, "Cannot clear output background");
                return;
            }
            send_ok(c, NULL);
            return;
        }
        if (hwed_app_set_output_media(output, path, "video", fit) != 0) {
            send_err(c, "Cannot set output background");
            return;
        }
        send_ok(c, NULL);
        return;
    }
    if (hwed_watch_set_current(path) != 0) {
        send_err(c, "Cannot set background");
        return;
    }
    send_ok(c, NULL);
}

static void handle_command(void *context, struct hwe_ipc_client *c, const char *line) {
    struct hwed_ipc *ipc = context;
    hwed_app_t *app = hwed_app_get();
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
    } else if (strcmp(cmd, "status") == 0) {
        handle_status(c);
    } else if (strcmp(cmd, "config") == 0) {
        handle_config(c);
    } else if (strcmp(cmd, "set") == 0) {
        handle_set(c, root);
    } else if (strcmp(cmd, "stop-output") == 0) {
        yyjson_val *vout = yyjson_obj_get(root, "output");
        const char *output = vout && yyjson_is_str(vout) ? yyjson_get_str(vout) : "";
        if (!*output) {
            send_err(c, "missing output");
        } else if (hwed_app_clear_output_media(output) != 0) {
            send_err(c, "Cannot stop output");
        } else {
            send_ok(c, NULL);
        }
    } else if (strcmp(cmd, "warm") == 0) {
        if (hwed_app_warm_renderer() == 0) send_ok(c, NULL);
        else send_err(c, "renderer cannot be warmed now");
    } else if (strcmp(cmd, "intro-prepare") == 0) {
        yyjson_val *vpath = yyjson_obj_get(root, "path");
        const char *path = yyjson_is_str(vpath) ? yyjson_get_str(vpath) : "";
        if (hwe_json_path(vpath) && path[0] == '/' && hwed_app_prepare_intro(path) == 0) send_ok(c, NULL);
        else send_err(c, "intro preparation failed");
    } else if (strcmp(cmd, "intro") == 0) {
        yyjson_val *vpath = yyjson_obj_get(root, "path");
        const char *path = vpath && yyjson_is_str(vpath) ? yyjson_get_str(vpath) : "";
        struct stat st;
        if (!hwe_json_path(vpath) || path[0] != '/' || stat(path, &st) != 0 ||
            !S_ISREG(st.st_mode) || access(path, R_OK) != 0) {
            send_err(c, "Invalid intro path");
            yyjson_doc_free(doc);
            return;
        }
        /* An intro starts from the shell's still, or with "start":
         * "first-frame" on its own first frame, for a shell that leaves the
         * background empty for it. */
        yyjson_val *vstart = yyjson_obj_get(root, "start");
        const char *start = vstart && yyjson_is_str(vstart) ? yyjson_get_str(vstart) : NULL;
        if (vstart && (!start || (strcmp(start, "still") != 0 && strcmp(start, "first-frame") != 0))) {
            send_err(c, "Intro start must be still or first-frame");
            yyjson_doc_free(doc);
            return;
        }
        if (yyjson_get_bool(yyjson_obj_get(root, "refresh"))) {
            char resolved[4096];
            if (hwed_watch_resolve_current(resolved, sizeof(resolved)) != 0) {
                send_err(c, "symlink unreadable");
                yyjson_doc_free(doc);
                return;
            }
            if (!hwed_app_intro_still_is(resolved)) {
                app->source_path[0] = '\0';
                app->loaded_path[0] = '\0';
                hwed_app_on_background_changed(resolved);
            }
        }
        /* "hold": a login intro waits on its first frame for intro-play. */
        bool hold = yyjson_get_bool(yyjson_obj_get(root, "hold"));
        if (hwed_app_start_intro(path, !start || strcmp(start, "still") == 0, hold) != 0) {
            send_err(c, "Intro start failed");
        } else {
            send_ok(c, NULL);
        }
    } else if (strcmp(cmd, "intro-status") == 0) {
        char *intro_line = NULL;
        if (asprintf(&intro_line, "{\"status\":\"ok\",\"running\":%s,\"result\":\"%s\"}",
                     hwed_app_intro_active() ? "true" : "false",
                     hwed_app_intro_result()) >= 0) {
            hwe_ipc_client_send(c, intro_line);
        } else {
            send_err(c, "intro status failed");
        }
        free(intro_line);
    } else if (strcmp(cmd, "intro-wait-shown") == 0) {
        hwed_app_wait_intro_shown(c);
    } else if (strcmp(cmd, "intro-play") == 0) {
        if (hwed_app_play_intro() < 0) send_err(c, "intro start failed");
        else send_ok(c, NULL);
    } else if (strcmp(cmd, "intro-stop") == 0) {
        hwed_app_stop_intro("intro cancelled");
        send_ok(c, NULL);
    } else if (strcmp(cmd, "refresh") == 0) {
        char resolved[4096];
        if (hwed_watch_resolve_current(resolved, sizeof(resolved)) == 0) {
            /* A playing intro already ends on this very still. */
            if (!hwed_app_intro_still_is(resolved)) {
                app->source_path[0] = '\0';
                app->loaded_path[0] = '\0';
                hwed_app_on_background_changed(resolved);
            }
            send_ok(c, NULL);
        } else {
            send_err(c, "symlink unreadable");
        }
    } else if (strcmp(cmd, "pause") == 0) {
        hwed_policy_set_manual_pause(app->policy, true);
        hwed_app_on_policy_changed();
        send_ok(c, NULL);
    } else if (strcmp(cmd, "resume") == 0) {
        hwed_policy_set_manual_pause(app->policy, false);
        hwed_app_on_policy_changed();
        send_ok(c, NULL);
    } else if (strcmp(cmd, "idle-pause") == 0) {
        hwed_policy_set_idle_pause(app->policy, true);
        hwed_app_on_policy_changed();
        send_ok(c, NULL);
    } else if (strcmp(cmd, "idle-resume") == 0) {
        hwed_policy_set_idle_pause(app->policy, false);
        hwed_app_on_policy_changed();
        send_ok(c, NULL);
    } else if (strcmp(cmd, "always-animate") == 0) {
        yyjson_val *v = yyjson_obj_get(root, "value");
        if (v && yyjson_is_bool(v)) {
            app->always_animate = yyjson_get_bool(v);
            hwed_app_on_policy_changed();
            send_ok(c, NULL);
        } else {
            send_err(c, "missing value");
        }
    } else if (strcmp(cmd, "reload-config") == 0) {
        char path[4096];
        hwe_config_t next;
        hwe_config_defaults(&next);
        if (hwe_config_path(path, sizeof(path)) == 0 && hwe_config_load(&next, path) == 0) {
            app->config = next;
            hwed_transcode_set_cache_limit(app->config.cache_max_mb);
            hwed_supervisor_fade(app->supervisor, app->config.fade_ms);
            hwed_app_on_policy_changed();
            send_ok(c, NULL);
        } else {
            send_err(c, "config load failed");
        }
    } else if (strcmp(cmd, "render-status") == 0) {
        if (!hwed_app_renderer_expected()) {
            char *line = NULL;
            char *path = hwe_json_quote(app->source_path);
            char *kind = hwe_json_quote(app->source_kind);
            bool video = strcmp(app->source_kind, "video") == 0 ||
                         strcmp(app->source_kind, "gif") == 0;
            if (path && kind &&
                asprintf(&line,
                         "{\"status\":\"ok\",\"engine\":\"shell\",\"path\":%s,\"kind\":%s,"
                         "\"paused\":false,\"ready\":true,\"outputs\":0,"
                         "\"has_video\":%s,\"has_still\":%s,\"time_pos\":-1.000,"
                         "\"hwdec\":\"no\",\"error\":\"\",\"skipped\":\"\"}",
                         path, kind, video ? "true" : "false", video ? "false" : "true") >= 0) {
                hwe_ipc_client_send(c, line);
            } else {
                send_err(c, "render unavailable");
            }
            free(line);
            free(path);
            free(kind);
        } else {
            char reply[8192];
            if (hwed_supervisor_send(app->supervisor, "{\"cmd\":\"status\"}", reply, sizeof(reply)) == 0) {
                hwe_ipc_client_send(c, reply);
            } else {
                send_err(c, "render unreachable");
            }
        }
    } else if (strcmp(cmd, "render-restart") == 0) {
        if (!hwed_app_renderer_expected()) {
            HWE_INFO("render-restart ignored while the shell draws the background");
            send_ok(c, "\"engine\":\"shell\"");
            yyjson_doc_free(doc);
            return;
        }
        hwed_supervisor_stop(app->supervisor);
        int started = hwed_supervisor_ensure_running(app->supervisor);
        if (started == 0) {
            hwed_app_on_renderer_restarted();
            send_ok(c, NULL);
        } else if (started > 0) {
            /* The main loop reloads the media when the socket appears. */
            send_ok(c, "\"starting\":true");
        } else {
            send_err(c, "render restart failed");
        }
    } else if (strcmp(cmd, "shutdown") == 0) {
        send_ok(c, NULL);
        app->running = false;
    } else {
        send_err(c, "unknown cmd");
    }
    yyjson_doc_free(doc);
}

struct hwed_ipc *hwed_ipc_new(const char *socket_path) {
    struct hwed_ipc *ipc;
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
    fcntl(hwe_ipc_server_fd(ipc->srv), F_SETFL, O_NONBLOCK);
    return ipc;
}

void hwed_ipc_free(struct hwed_ipc *ipc) {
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

int hwed_ipc_fd(struct hwed_ipc *ipc) {
    return ipc ? hwe_ipc_server_fd(ipc->srv) : -1;
}

int hwed_ipc_pollfds(struct hwed_ipc *ipc, struct pollfd *fds) {
    int n = 0;
    for (int i = 0; ipc && i < MAX_CLIENTS; i++) {
        if (ipc->clients[i].fd >= 0)
            fds[n++] = (struct pollfd){.fd = ipc->clients[i].fd, .events = hwe_ipc_client_events(&ipc->clients[i])};
    }
    return n;
}

void hwed_ipc_accept(struct hwed_ipc *ipc) {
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

void hwed_ipc_poll_clients(struct hwed_ipc *ipc) {
    if (!ipc) return;
    int64_t now = hwe_ipc_now_ms();
    for (int i = 0; i < MAX_CLIENTS; i++) {
        hwe_ipc_client_poll(&ipc->clients[i], now, handle_command, ipc);
    }
}
