#pragma once

#include <stdbool.h>

typedef struct hwed_async_job hwed_async_job_t;

struct hwed_async_result {
    int ok;
    char out[4096];
};

int hwed_transcode_gif(const char *gif_path, int fps, int crf, int max_w, int max_h,
                       char *out_mp4, unsigned long out_len);
int hwed_transcode_poster(const char *video_path, char *out_png, unsigned long out_len);

int hwed_transcode_gif_path(const char *gif_path, int fps, int crf, int max_w, int max_h,
                            char *out_mp4, unsigned long out_len);
int hwed_transcode_poster_path(const char *video_path, char *out_png, unsigned long out_len);
bool hwed_transcode_file_ready(const char *path);

void hwed_transcode_set_cache_limit(int max_mb);
void hwed_transcode_prune_cache(void);
void hwed_transcode_cleanup_cache(void);

hwed_async_job_t *hwed_async_gif(const char *gif_path, int fps, int crf, int max_w, int max_h);
hwed_async_job_t *hwed_async_poster(const char *video_path);
int hwed_async_job_fd(hwed_async_job_t *job);
const char *hwed_async_job_input(hwed_async_job_t *job);
int hwed_async_job_finish(hwed_async_job_t *job, struct hwed_async_result *result);
void hwed_async_job_free(hwed_async_job_t *job);
