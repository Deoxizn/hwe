#include "render.h"
#include "log.h"
#include "xdg.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef __GLIBC__
#include <malloc.h>
#endif

#include "egl.h"
#include "feed.h"
#include "render_ipc.h"
#include "common_ipc.h"
#include "mpv.h"
#include "still.h"
#include "wayland.h"

static hwe_app_t g_app;
static int g_sigpipe[2];
static int g_last_max_w = -1;
static int g_last_max_h = -1;
/* Poll-set room for one mpv instance per output plus the shared global one.
 * 32 outputs is far past any real setup; more outputs just share the global. */
#define HWE_RENDER_MAX_OUTPUTS 32

hwe_app_t *hwe_app_get(void) {
    return &g_app;
}

void hwe_app_request_render(void) {
    hwe_wayland_request_render(g_app.wl);
}

void hwe_app_on_outputs_changed(void) {
    if (g_app.wl && g_app.egl) {
        hwe_wayland_attach_egl(g_app.wl, g_app.egl);
    }
}

static int fail_init(void) {
    close(g_sigpipe[0]);
    close(g_sigpipe[1]);
    return 1;
}

/* Media buffers are large and long-lived, and glibc keeps freed blocks
 * resident by default. Returning them to the OS trims roughly 30 MiB of
 * RSS for a 4K video with no measurable CPU cost. */
static void tune_allocator(void) {
#ifdef __GLIBC__
    mallopt(M_TRIM_THRESHOLD, 0);
    mallopt(M_MMAP_THRESHOLD, 128 * 1024);
#endif
}

static void on_signal(int sig) {
    int saved_errno = errno;
    (void)sig;
    if (g_app.running) {
        char c = 'q';
        ssize_t n = write(g_sigpipe[1], &c, 1);
        (void)n;
    }
    errno = saved_errno;
}

static void cleanup(void) {
    hwe_render_ipc_free(g_app.ipc);
    hwe_feed_free(g_app.feed);
    hwe_still_free(g_app.transition);
    hwe_still_free(g_app.still);
    if (g_app.wl) {
        for (hwe_output_t *out = hwe_wayland_outputs(g_app.wl); out; out = out->next) {
            hwe_mpv_free(out->mpv);
            out->mpv = NULL;
        }
    }
    hwe_mpv_free(g_app.mpv);
    hwe_wayland_destroy_outputs(g_app.wl);
    hwe_egl_free(g_app.egl);
    g_app.egl = NULL;
    hwe_wayland_free(g_app.wl);
}

static void usage(const char *argv0) {
    fprintf(stderr,
            "Usage: %s [options]\n"
            "  --socket PATH   IPC socket path (default: $XDG_RUNTIME_DIR/hwe/render.sock)\n"
            "  --verbose       Enable debug logging\n"
            "  --help          Show this help\n",
            argv0);
}

int main(int argc, char **argv) {
    char socket_path[4096];
    char feed_path[4096];
    bool verbose = false;
    int i;

    /* Before Wayland or EGL. NVIDIA's driver can start threads inside
     * eglInitialize (for example with __GL_THREADED_OPTIMIZATIONS=1), and
     * setenv races with getenv on those threads. Other drivers ignore the
     * variable. An existing value, including an empty one, is left alone. */
    setenv("CUDA_DISABLE_PERF_BOOST", "1", 0);

    if (hwe_socket_path_render(socket_path, sizeof(socket_path)) != 0) {
        fprintf(stderr, "hwe-render: cannot resolve socket path\n");
        return 1;
    }
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--socket") == 0 && i + 1 < argc) {
            snprintf(socket_path, sizeof(socket_path), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--verbose") == 0 || strcmp(argv[i], "-v") == 0) {
            verbose = true;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage(argv[0]);
            return 0;
        } else {
            usage(argv[0]);
            return 1;
        }
    }

    hwe_log_init("hwe-render", verbose ? HWE_LOG_DEBUG : HWE_LOG_INFO);
    tune_allocator();

    if (pipe2(g_sigpipe, O_NONBLOCK | O_CLOEXEC) != 0) {
        HWE_ERROR("pipe failed");
        return 1;
    }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    memset(&g_app, 0, sizeof(g_app));
    g_app.running = true;

    g_app.wl = hwe_wayland_new();
    if (!g_app.wl) {
        HWE_ERROR("wayland init failed");
        return fail_init();
    }
    g_app.egl = hwe_egl_new(g_app.wl);
    if (!g_app.egl) {
        HWE_ERROR("egl init failed");
        hwe_wayland_free(g_app.wl);
        return fail_init();
    }
    hwe_wayland_set_egl(g_app.wl, g_app.egl);
    hwe_app_on_outputs_changed();
    g_app.mpv = hwe_mpv_new(g_app.wl, false);
    if (!g_app.mpv) {
        HWE_ERROR("libmpv init failed");
        cleanup();
        return fail_init();
    }
    g_app.still = hwe_still_new(g_app.wl, g_app.egl);
    if (!g_app.still) {
        HWE_ERROR("still init failed");
        cleanup();
        return fail_init();
    }
    /* Holds the outgoing still while a video fades in over it. */
    g_app.transition = hwe_still_new(g_app.wl, g_app.egl);
    if (!g_app.transition) {
        HWE_ERROR("transition init failed");
        cleanup();
        return fail_init();
    }
    g_app.fade_ms = 250;
    g_app.ipc = hwe_render_ipc_new(socket_path);
    if (!g_app.ipc) {
        HWE_ERROR("ipc init failed");
        cleanup();
        return fail_init();
    }
    if (hwe_socket_path_sibling(socket_path, "lock-feed.sock", feed_path, sizeof(feed_path)) != 0) {
        HWE_ERROR("cannot resolve feed socket path");
        cleanup();
        return fail_init();
    }
    g_app.feed = hwe_feed_new(feed_path, g_app.egl);
    if (!g_app.feed) {
        HWE_ERROR("feed init failed");
        cleanup();
        return fail_init();
    }

    HWE_INFO("ready, socket=%s", socket_path);

    while (g_app.running) {
        int max_w = 0;
        int max_h = 0;
        int wlfd = hwe_wayland_fd(g_app.wl);
        bool wl_want_write = false;
        int wl_prepared = 0;
        for (int tries = 0; tries < 2; tries++) {
            if (hwe_wayland_dispatch_pending(g_app.wl) < 0) {
                g_app.running = false;
                break;
            }
            if (!g_app.feeding) {
                hwe_wayland_render_pending(g_app.wl);
            }
            if (wlfd < 0) {
                break;
            }
            int prep = hwe_wayland_prepare_read(g_app.wl, &wl_want_write);
            if (prep < 0) {
                HWE_ERROR("wayland prepare_read failed");
                g_app.running = false;
                break;
            }
            if (prep == 0) {
                wl_prepared = 1;
                break;
            }
        }
        if (!g_app.running) break;
        hwe_wayland_outputs_max_size(g_app.wl, &max_w, &max_h);
        hwe_feed_set_target_size(g_app.feed, max_w, max_h);
        if (max_w != g_last_max_w || max_h != g_last_max_h) {
            /* A still texture is cut for the output that decoded it. Give a
             * larger output the extra detail. */
            if (hwe_render_ipc_reload_still(g_app.ipc)) {
                g_last_max_w = max_w;
                g_last_max_h = max_h;
            }
        }
        int ipcfd = hwe_render_ipc_fd(g_app.ipc);
        int feedfd = hwe_feed_fd(g_app.feed);
        int stillfd = hwe_still_fd(g_app.still);
        int transitionfd = hwe_still_fd(g_app.transition);
        /* One mpv instance per output that plays video, plus the shared
         * global instance. Instances are created lazily on first load, so
         * this list grows with the outputs that actually play video. */
        struct hwe_mpv *mpv_list[HWE_RENDER_MAX_OUTPUTS + 1];
        bool mpv_fired[HWE_RENDER_MAX_OUTPUTS + 1];
        int n_mpv = 0;
        if (g_app.mpv) {
            mpv_list[n_mpv++] = g_app.mpv;
        }
        for (hwe_output_t *out = hwe_wayland_outputs(g_app.wl);
             out && n_mpv < HWE_RENDER_MAX_OUTPUTS + 1; out = out->next) {
            if (out->mpv) {
                mpv_list[n_mpv++] = out->mpv;
            }
        }
        for (int j = 0; j < n_mpv; j++) {
            mpv_fired[j] = false;
        }
        struct pollfd pfds[7 + HWE_IPC_MAX_CLIENTS + HWE_FEED_MAX_CLIENTS + HWE_RENDER_MAX_OUTPUTS];
        int n = 0;
        int wl_pfd_idx = -1;
        int rc;
        pfds[n].fd = g_sigpipe[0];
        pfds[n].events = POLLIN;
        n++;
        if (wl_prepared) {
            wl_pfd_idx = n;
            pfds[n].fd = wlfd;
            pfds[n].events = POLLIN | (wl_want_write ? POLLOUT : 0);
            n++;
        }
        if (ipcfd >= 0) {
            pfds[n].fd = ipcfd;
            pfds[n].events = POLLIN;
            n++;
        }
        if (feedfd >= 0) {
            pfds[n].fd = feedfd;
            pfds[n].events = POLLIN;
            n++;
        }
        for (int j = 0; j < n_mpv; j++) {
            int fd = hwe_mpv_fd(mpv_list[j]);
            if (fd >= 0) {
                pfds[n].fd = fd;
                pfds[n].events = POLLIN;
                n++;
            }
        }
        if (stillfd >= 0) {
            pfds[n].fd = stillfd;
            pfds[n].events = POLLIN;
            n++;
        }
        if (transitionfd >= 0) {
            pfds[n].fd = transitionfd;
            pfds[n].events = POLLIN;
            n++;
        }
        int n_ipc_clients = hwe_render_ipc_pollfds(g_app.ipc, &pfds[n]);
        n += n_ipc_clients;
        int n_feed_clients = hwe_feed_pollfds(g_app.feed, &pfds[n]);
        n += n_feed_clients;
        /* If prepare_read dispatched events on both retries, poll non-blocking
         * so signals/IPC run and the next loop draws immediately without sleeping. */
        rc = poll(pfds, (nfds_t)n,
                  (wlfd >= 0 && !wl_prepared) ? 0 :
                  (hwe_still_busy(g_app.still) || hwe_still_busy(g_app.transition)) ? 200 :
                  (n_ipc_clients > 0 || n_feed_clients > 0 ||
                   (!g_app.feeding && !g_app.preparing &&
                    hwe_wayland_has_pending_retry(g_app.wl))) ? 1000 : -1);
        if (rc < 0) {
            if (wl_prepared) hwe_wayland_cancel_read(g_app.wl);
            if (errno == EINTR) {
                continue;
            }
            HWE_ERROR("poll failed: %s", strerror(errno));
            break;
        }
        if (wl_prepared) {
            short wl_revents = wl_pfd_idx >= 0 ? pfds[wl_pfd_idx].revents : 0;
            bool readable = (wl_revents & (POLLIN | POLLHUP | POLLERR)) != 0;
            bool writable = (wl_revents & POLLOUT) != 0;
            if (hwe_wayland_finish_read(g_app.wl, readable, writable) != 0) {
                HWE_ERROR("wayland dispatch failed");
                g_app.running = false;
            }
        }
        for (i = 0; i < n; i++) {
            if (!(pfds[i].revents & (POLLIN | POLLHUP | POLLERR))) {
                continue;
            }
            if (pfds[i].fd == g_sigpipe[0]) {
                char c;
                while (read(g_sigpipe[0], &c, 1) == 1) {
                }
                g_app.running = false;
                break;
            } else if (pfds[i].fd == ipcfd) {
                hwe_render_ipc_accept(g_app.ipc);
            } else if (pfds[i].fd == feedfd) {
                hwe_feed_accept(g_app.feed);
            } else {
                /* Still/transition fds only wake the poll; mpv fds mark
                 * their own instance ready. */
                for (int j = 0; j < n_mpv; j++) {
                    if (pfds[i].fd == hwe_mpv_fd(mpv_list[j])) {
                        mpv_fired[j] = true;
                    }
                }
            }
        }
        if (!g_app.running) break;
        hwe_render_ipc_poll_clients(g_app.ipc);
        hwe_render_ipc_poll_still(g_app.ipc);
        if (hwe_still_busy(g_app.transition) && hwe_still_poll(g_app.transition) != 0) {
            hwe_app_request_render();
        }
        struct hwe_mpv *feed_mpv = hwe_app_feed_mpv();
        hwe_feed_poll_clients(g_app.feed, feed_mpv);
        for (int j = 0; j < n_mpv; j++) {
            struct hwe_mpv *m = mpv_list[j];
            if (!mpv_fired[j] || !hwe_mpv_process_updates(m)) {
                continue;
            }
            if (m == g_app.mpv && g_app.preparing && !hwe_mpv_ready(m)) {
                hwe_wayland_outputs_max_size(g_app.wl, &max_w, &max_h);
                if (hwe_mpv_prepare_frame(m, max_w, max_h) == 0)
                    hwe_mpv_report_swap(m);
            } else if (g_app.feeding && m == feed_mpv) {
                if (hwe_feed_publish(g_app.feed, m) == 0) {
                    hwe_mpv_report_swap(m);
                }
            } else {
                hwe_app_request_render();
            }
        }
    }

    HWE_INFO("shutdown");
    cleanup();
    close(g_sigpipe[0]);
    close(g_sigpipe[1]);
    return 0;
}
