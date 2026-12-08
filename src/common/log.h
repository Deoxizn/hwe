#pragma once

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>

typedef enum {
    HWE_LOG_DEBUG = 0,
    HWE_LOG_INFO = 1,
    HWE_LOG_WARN = 2,
    HWE_LOG_ERROR = 3,
} hwe_log_level_t;

void hwe_log_init(const char *tag, hwe_log_level_t level);
void hwe_log_set_level(hwe_log_level_t level);

void hwe_log(hwe_log_level_t level, const char *file, int line, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

#define HWE_DEBUG(...) hwe_log(HWE_LOG_DEBUG, __FILE__, __LINE__, __VA_ARGS__)
#define HWE_INFO(...) hwe_log(HWE_LOG_INFO, __FILE__, __LINE__, __VA_ARGS__)
#define HWE_WARN(...) hwe_log(HWE_LOG_WARN, __FILE__, __LINE__, __VA_ARGS__)
#define HWE_ERROR(...) hwe_log(HWE_LOG_ERROR, __FILE__, __LINE__, __VA_ARGS__)
