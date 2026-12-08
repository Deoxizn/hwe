#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    HWE_KIND_UNKNOWN = 0,
    HWE_KIND_STILL = 1,
    HWE_KIND_VIDEO = 2,
    HWE_KIND_GIF = 3,
} hwe_media_kind_t;

hwe_media_kind_t hwe_kind_from_path(const char *path);
const char *hwe_kind_to_string(hwe_media_kind_t kind);

bool hwe_has_suffix_ci(const char *path, const char *suffix);
void hwe_trim(char *s);
