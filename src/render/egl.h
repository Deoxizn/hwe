#pragma once

#include <stdint.h>

struct hwe_egl;
struct hwe_wayland;
struct hwe_output;

struct hwe_egl *hwe_egl_new(struct hwe_wayland *wl);
void hwe_egl_free(struct hwe_egl *egl);
int hwe_egl_make_current(struct hwe_egl *egl);

void *hwe_egl_display(struct hwe_egl *egl);
void *hwe_egl_context(struct hwe_egl *egl);
void *hwe_egl_config(struct hwe_egl *egl);

void *hwe_egl_create_window_surface(struct hwe_egl *egl, void *egl_window);
void hwe_egl_destroy_output(struct hwe_egl *egl, struct hwe_output *out);

int hwe_egl_prepare_output(struct hwe_egl *egl, struct hwe_output *out);
int hwe_egl_swap_output(struct hwe_egl *egl, struct hwe_output *out);
void hwe_egl_clear_output(struct hwe_egl *egl, struct hwe_output *out, float r, float g, float b,
                          float a);

unsigned int hwe_egl_tex_from_rgba(struct hwe_egl *egl, const uint8_t *rgba, int w, int h);
void hwe_egl_tex_free(struct hwe_egl *egl, unsigned int tex);
void hwe_egl_draw_texture(struct hwe_egl *egl, struct hwe_output *out, unsigned int tex,
                          float alpha, int tex_w, int tex_h);
void hwe_egl_draw_texture_overlay(struct hwe_egl *egl, struct hwe_output *out, unsigned int tex,
                                  float alpha, int tex_w, int tex_h);
