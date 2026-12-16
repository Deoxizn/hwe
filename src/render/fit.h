#pragma once

/* How media is fitted into an output.
 *
 * CONTAIN is the legacy default (whole image, letterboxed). ZOOM fills the
 * output and crops. FILL_H / FILL_V fill one axis and keep the aspect on the
 * other (cropping or banding). ACTUAL draws at the texture's own pixel size,
 * centered. STRETCH fills exactly, discarding aspect. */
typedef enum {
    HWE_FIT_CONTAIN = 0,
    HWE_FIT_ZOOM,
    HWE_FIT_FILL_H,
    HWE_FIT_FILL_V,
    HWE_FIT_ACTUAL,
    HWE_FIT_STRETCH,
} hwe_fit_t;

/* Parse an IPC name. Accepts the canonical names, Wallcraft's keys, and a few
 * obvious aliases. Returns -1 when unknown. */
int hwe_fit_parse(const char *name);

/* Canonical IPC name, never NULL. */
const char *hwe_fit_name(int fit);

/* UV scale and offset for sampling the texture. */
void hwe_fit_uv(int fit, int tex_w, int tex_h, int out_w, int out_h,
                float *scale_u, float *scale_v, float *off_u, float *off_v);

/* Video is drawn by mpv, so its fit becomes mpv settings: whether to keep the
 * aspect, the logarithmic zoom, and the panscan crop (0..1). */
void hwe_fit_video(int fit, int tex_w, int tex_h, int out_w, int out_h,
                   int *keep_aspect, double *video_zoom, double *panscan);

/* Vertex scale in output space: 1 fills the output, less letterboxes it.
 * Centered, so no position offset is needed. */
void hwe_fit_pos(int fit, int tex_w, int tex_h, int out_w, int out_h,
                 float *pos_x, float *pos_y);
