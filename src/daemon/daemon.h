#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include <sys/types.h>

#include "config.h"
#include "transcode.h"

struct hwed_watch;
struct hwed_hypr;
struct hwed_power;
struct hwed_policy;
struct hwed_ipc;
struct hwed_supervisor;
struct hwe_ipc_client;

#define HWE_INTRO_SHOWN_WAITERS 4

enum hwed_engine {
    HWE_ENGINE_NONE = 0,
    HWE_ENGINE_SHELL = 1,
    HWE_ENGINE_RENDERER = 2,
};

enum hwed_intro_phase {
    HWE_INTRO_IDLE = 0,
    HWE_INTRO_PREPARING = 1,
    HWE_INTRO_PLAYING = 2,
    HWE_INTRO_FINISHING = 3,
};

#define HWE_MAX_OUTPUT_MEDIA 16

typedef struct hwed_output_media {
    char name[128];
    char path[4096];
    char kind[16];
    char fit[24];
    /* Readiness of this output's own video: pending from the load until the
     * renderer reports the output ready, with a deadline after which the
     * load fails instead of drawing nothing forever. ready/time_pos/swaps
     * are the last values the renderer reported for this output, so
     * "loaded but not drawing" is visible in status output. */
    bool pending;
    bool ready;
    double time_pos;
    uint64_t swaps;
    int64_t deadline_ms;
    /* A second per-output mpv instance initializes its EGL/CUDA context
     * lazily and can outlast the normal deadline. Extend up to this point
     * while the renderer shows the video still initializing. */
    int64_t hard_deadline_ms;
} hwed_output_media_t;

typedef struct hwed_app {
    hwe_config_t config;
    struct hwed_watch *watch;
    struct hwed_hypr *hypr;
    struct hwed_power *power;
    struct hwed_policy *policy;
    struct hwed_ipc *ipc;
    struct hwed_supervisor *supervisor;
    bool running;
    bool always_animate;

    int engine;
    int shell_enabled; /* -1 unknown, 0 disabled, 1 enabled */
    /* A video is loading behind the shell's still; the shell lets go once
     * the renderer has drawn its first frame. */
    bool handoff_pending;
    /* The renderer holds the outgoing still until it accepts transition-start. */
    bool transition_release_pending;
    int64_t shell_stop_at_ms;
    int64_t shell_retry_at_ms;
    /* A shell call that timed out may still run once the busy shell gets to
     * it, so after a failed release the shell is asked to draw the still again. */
    bool shell_resync;
    int64_t renderer_retry_at_ms;
    /* Until this time a shell hwed has never reached may still be starting. */
    int64_t shell_start_until_ms;
    int64_t renderer_warm_until_ms;
    bool intro_prepared;
    int intro_prepared_fd;
    dev_t intro_prepared_dev;
    ino_t intro_prepared_ino;
    off_t intro_prepared_size;
    struct timespec intro_prepared_mtime;
    struct timespec intro_prepared_ctime;
    /* A login intro prepared at startup: until this time the shell keeps the
     * still it draws by itself, without a handoff the intro would undo. */
    int64_t login_intro_until_ms;
    char login_intro_still[4096];

    char source_path[4096];
    char source_kind[16];
    /* The linked still's theme loop, the still while that loop is the source,
     * a loop that failed, and when a newly linked still may start its loop. */
    char loop_path[4096];
    char loop_still[4096];
    char loop_failed[4096];
    int64_t loop_at_ms;

    char loaded_path[4096];
    char loaded_kind[16];

    /* Per-output media driven over IPC (Wallcraft): one entry per output
     * name, held in memory only, never persisted. The single background
     * symlink stays the all-outputs source; a global load supersedes these
     * entries, and a renderer restart drops them (the driver re-drives). */
    hwed_output_media_t output_media[HWE_MAX_OUTPUT_MEDIA];
    int output_media_count;

    /* The media that proved it plays, and the previous media captured when a
     * new load starts. A video that never presents a frame falls back to it. */
    char last_good_path[4096];
    char last_good_kind[16];
    char restore_path[4096];
    char restore_kind[16];
    /* The still on screen when a video load starts, so the renderer can fade
     * the new video in over it. */
    char transition_from[4096];
    bool media_pending;
    bool media_ready;
    int64_t media_deadline_ms;

    hwed_async_job_t *job;
    bool job_is_poster;
    char fail_path[4096];
    char poster_fail_path[4096];
    int render_paused; /* -1 unknown, 0 playing, 1 paused */
    int render_feeding; /* 1 while the lock feed owns the renderer */
    int intro_active; /* 1 while a one-shot intro video owns the renderer */
    int intro_phase;
    int intro_from_still; /* 1 when the intro starts from the shell's still */
    int intro_release_first; /* 1 while a login intro waits for the shell to let go */
    int intro_hold; /* 1 while an intro shows its first frame, paused, until asked to play */
    int64_t intro_hold_until_ms; /* when a held intro plays anyway */
    char intro_path[4096];
    bool intro_shown; /* the intro's first frame reached the screen */
    bool intro_renderer_lost; /* the renderer restarted under the intro, which it no longer has */
    /* Requests answered once the intro's first frame is on screen, or the intro
     * ends without it. Each slot is a client and the generation it had. */
    struct hwe_ipc_client *intro_shown_waiters[HWE_INTRO_SHOWN_WAITERS];
    uint64_t intro_shown_generations[HWE_INTRO_SHOWN_WAITERS];
    dev_t intro_still_dev; /* the still file the intro started from and ends on */
    ino_t intro_still_ino;
    char intro_result[16];
    int64_t intro_deadline_ms;
    /* A shell too busy to release its still is asked again until the deadline. */
    int64_t intro_handoff_retry_at_ms;
    /* The playing clip is paused while the shell holds its still. */
    bool intro_handoff_paused;
    int64_t intro_phase_deadline_ms;
    unsigned long source_generation;
} hwed_app_t;

hwed_app_t *hwed_app_get(void);

int hwed_app_set_output_media(const char *output, const char *path, const char *kind, const char *fit);
int hwed_app_clear_output_media(const char *output);

void hwed_app_on_background_changed(const char *resolved_path);
void hwed_app_on_policy_changed(void);
void hwed_app_on_job_done(void);
void hwed_app_on_renderer_restarted(void);
void hwed_app_apply_policy(void);
const char *hwed_app_engine(void);
bool hwed_app_renderer_expected(void);
void hwed_app_refresh_monitors_if_idle(void);

int hwed_app_start_intro(const char *path, bool from_still, bool hold);
int hwed_app_play_intro(void);
int hwed_app_warm_renderer(void);
int hwed_app_prepare_intro(const char *path);
void hwed_app_poll_intro(void);
void hwed_app_stop_intro(const char *reason);
bool hwed_app_intro_active(void);
bool hwed_app_intro_still_is(const char *path);
const char *hwed_app_intro_result(void);
void hwed_app_wait_intro_shown(struct hwe_ipc_client *client);
