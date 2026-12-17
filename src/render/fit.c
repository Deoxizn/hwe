#include "fit.h"

#include <math.h>
#include <string.h>

static const char *const fit_names[] = {
    "contain", "zoom", "fill-horizontal", "fill-vertical", "actual", "stretch",
};

int hwe_fit_parse(const char *name) {
    int i;
    if (!name || !*name) return HWE_FIT_CONTAIN;
    for (i = 0; i < (int)(sizeof(fit_names) / sizeof(fit_names[0])); i++) {
        if (strcmp(name, fit_names[i]) == 0) return i;
    }
    /* Wallcraft's keys and the short spellings the UI uses. */
    if (strcmp(name, "fitHeight") == 0 || strcmp(name, "fill-vertical") == 0) return HWE_FIT_FILL_V;
    if (strcmp(name, "fitWidth") == 0 || strcmp(name, "fill-horizontal") == 0) return HWE_FIT_FILL_H;
    if (strcmp(name, "cover") == 0) return HWE_FIT_ZOOM;
    if (strcmp(name, "none") == 0) return HWE_FIT_ACTUAL;
    return -1;
}

const char *hwe_fit_name(int fit) {
    if (fit < 0 || fit >= (int)(sizeof(fit_names) / sizeof(fit_names[0]))) return fit_names[HWE_FIT_CONTAIN];
    return fit_names[fit];
}

void hwe_fit_uv(int fit, int tex_w, int tex_h, int out_w, int out_h,
                float *scale_u, float *scale_v, float *off_u, float *off_v) {
    float su = 1.0f, sv = 1.0f, ou = 0.0f, ov = 0.0f;
    if (tex_w > 0 && tex_h > 0 && out_w > 0 && out_h > 0) {
        float src = (float)tex_w / (float)tex_h;
        float dst = (float)out_w / (float)out_h;
        switch (fit) {
        case HWE_FIT_ZOOM:
            /* Cover: sample a sub-rect so the visible part keeps its aspect. */
            if (dst > src) sv = src / dst;
            else su = dst / src;
            break;
        case HWE_FIT_FILL_H:
            /* Fill the width; crop vertically when the output is wider. */
            if (dst > src) sv = src / dst;
            break;
        case HWE_FIT_FILL_V:
            if (dst < src) su = dst / src;
            break;
        case HWE_FIT_ACTUAL:
            /* 1:1 pixels: crop when the texture is larger than the output. */
            if (tex_w > out_w) su = (float)out_w / (float)tex_w;
            if (tex_h > out_h) sv = (float)out_h / (float)tex_h;
            break;
        case HWE_FIT_STRETCH:
        case HWE_FIT_CONTAIN:
        default:
            break;
        }
        ou = (1.0f - su) * 0.5f;
        ov = (1.0f - sv) * 0.5f;
    }
    if (scale_u) *scale_u = su;
    if (scale_v) *scale_v = sv;
    if (off_u) *off_u = ou;
    if (off_v) *off_v = ov;
}

void hwe_fit_pos(int fit, int tex_w, int tex_h, int out_w, int out_h,
                 float *pos_x, float *pos_y) {
    float px = 1.0f, py = 1.0f;
    if (tex_w > 0 && tex_h > 0 && out_w > 0 && out_h > 0) {
        float src = (float)tex_w / (float)tex_h;
        float dst = (float)out_w / (float)out_h;
        switch (fit) {
        case HWE_FIT_CONTAIN:
            if (dst > src) px = src / dst;
            else py = dst / src;
            break;
        case HWE_FIT_FILL_H:
            if (dst <= src) py = dst / src;
            break;
        case HWE_FIT_FILL_V:
            if (dst >= src) px = src / dst;
            break;
        case HWE_FIT_ACTUAL:
            px = (float)tex_w / (float)out_w;
            py = (float)tex_h / (float)out_h;
            if (px > 1.0f) px = 1.0f;
            if (py > 1.0f) py = 1.0f;
            break;
        case HWE_FIT_ZOOM:
        case HWE_FIT_STRETCH:
        default:
            break;
        }
    }
    if (pos_x) *pos_x = px;
    if (pos_y) *pos_y = py;
}

void hwe_fit_video(int fit, int tex_w, int tex_h, int out_w, int out_h,
                   int *keep_aspect, double *video_zoom, double *panscan) {
    int keep = 1;
    double zoom = 0.0;
    double pan = 0.0;
    /* Stretch needs no size: keepaspect=no is right the moment it is asked. */
    if (fit == HWE_FIT_STRETCH) keep = 0;
    if (tex_w > 0 && tex_h > 0 && out_w > 0 && out_h > 0) {
        double contain = fmin((double)out_w / tex_w, (double)out_h / tex_h);
        double want = contain;
        if (fit == HWE_FIT_STRETCH) {
            keep = 0;
        } else if (fit == HWE_FIT_ZOOM) {
            want = fmax((double)out_w / tex_w, (double)out_h / tex_h);
        } else if (fit == HWE_FIT_FILL_H) {
            want = (double)out_w / tex_w;
        } else if (fit == HWE_FIT_FILL_V) {
            want = (double)out_h / tex_h;
        } else if (fit == HWE_FIT_ACTUAL) {
            want = 1.0;
        }
        if (keep && contain > 0 && want > contain) {
            zoom = log2(want / contain);
            pan = 1.0;
        } else if (keep && contain > 0 && want < contain) {
            zoom = log2(want / contain);
        }
    }
    if (keep_aspect) *keep_aspect = keep;
    if (video_zoom) *video_zoom = zoom;
    if (panscan) *panscan = pan;
}
