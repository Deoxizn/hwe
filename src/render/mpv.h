#pragma once

#include <stdbool.h>

struct hwe_mpv;
struct hwe_wayland;
struct hwe_output;

struct hwe_mpv *hwe_mpv_new(struct hwe_wayland *wl);
void hwe_mpv_free(struct hwe_mpv *m);

int hwe_mpv_load(struct hwe_mpv *m, const char *path, bool loop);
void hwe_mpv_stop(struct hwe_mpv *m);
void hwe_mpv_set_paused(struct hwe_mpv *m, bool paused);
void hwe_mpv_set_muted(struct hwe_mpv *m, bool muted);
void hwe_mpv_set_fit(struct hwe_mpv *m, int fit, int tex_w, int tex_h, int out_w, int out_h);
bool hwe_mpv_eof(struct hwe_mpv *m);

bool hwe_mpv_has_video(struct hwe_mpv *m);
bool hwe_mpv_is_paused(struct hwe_mpv *m);
bool hwe_mpv_ready(struct hwe_mpv *m);
bool hwe_mpv_has_frame(struct hwe_mpv *m);
const char *hwe_mpv_path(struct hwe_mpv *m);
int hwe_mpv_video_size(struct hwe_mpv *m, int *w, int *h);

int hwe_mpv_fd(struct hwe_mpv *m);
bool hwe_mpv_process_updates(struct hwe_mpv *m);
void hwe_mpv_render_output(struct hwe_mpv *m, struct hwe_output *out);
int hwe_mpv_render_fbo(struct hwe_mpv *m, int fbo, int w, int h);
int hwe_mpv_prepare_frame(struct hwe_mpv *m, int w, int h);
int hwe_mpv_snapshot(struct hwe_mpv *m, const char *path, int w, int h);
void hwe_mpv_report_swap(struct hwe_mpv *m);
double hwe_mpv_time_pos(struct hwe_mpv *m);
/* How many copies of the file the current loop plays as; 1 for a file on its own. */
int hwe_mpv_loop_copies(struct hwe_mpv *m);
const char *hwe_mpv_error(struct hwe_mpv *m);
const char *hwe_mpv_hwdec(struct hwe_mpv *m);
