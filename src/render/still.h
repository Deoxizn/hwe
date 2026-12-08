#pragma once

#include <stdbool.h>

struct hwe_still;
struct hwe_wayland;
struct hwe_egl;
struct hwe_output;

struct hwe_still *hwe_still_new(struct hwe_wayland *wl, struct hwe_egl *egl);
void hwe_still_free(struct hwe_still *s);

int hwe_still_start(struct hwe_still *s, const char *path, int max_w, int max_h);
int hwe_still_poll(struct hwe_still *s);
int hwe_still_fd(struct hwe_still *s);
void hwe_still_cancel(struct hwe_still *s);
bool hwe_still_busy(struct hwe_still *s);
bool hwe_still_transition_waiting(struct hwe_still *s);
int hwe_still_decoded_max(struct hwe_still *s, int *w, int *h);

void hwe_still_unload(struct hwe_still *s);
bool hwe_still_has_image(struct hwe_still *s);
const char *hwe_still_path(struct hwe_still *s);

bool hwe_still_render_output(struct hwe_still *s, struct hwe_output *out);
void hwe_still_render_opaque(struct hwe_still *s, struct hwe_output *out);
bool hwe_still_render_overlay(struct hwe_still *s, struct hwe_output *out);
void hwe_still_set_fade_ms(struct hwe_still *s, int ms);
void hwe_still_set_fade_out(struct hwe_still *s, int ms);
void hwe_still_set_fade_in(struct hwe_still *s, int ms);
void hwe_still_set_held(struct hwe_still *s, bool held);
bool hwe_still_fade_done(struct hwe_still *s);
bool hwe_still_fades_out(struct hwe_still *s);
bool hwe_still_held(struct hwe_still *s);
bool hwe_still_needs_frames(struct hwe_still *s);
bool hwe_still_opaque(struct hwe_still *s);
