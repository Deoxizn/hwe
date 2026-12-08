#include "log.h"

#include <sys/types.h>
#include <time.h>
#include <unistd.h>

static const char *g_tag = "hwe";
static hwe_log_level_t g_level = HWE_LOG_INFO;

void hwe_log_init(const char *tag, hwe_log_level_t level) {
    if (tag) {
        g_tag = tag;
    }
    g_level = level;
}

void hwe_log_set_level(hwe_log_level_t level) {
    g_level = level;
}

void hwe_log(hwe_log_level_t level, const char *file, int line, const char *fmt, ...) {
    if (!fmt) return;
    static const char *names[] = { "DEBUG", "INFO", "WARN", "ERROR" };
    FILE *out;
    struct timespec ts;
    struct tm tm;
    char tbuf[32];
    va_list ap;

    if (level < g_level) {
        return;
    }
    out = level >= HWE_LOG_WARN ? stderr : stdout;
    clock_gettime(CLOCK_REALTIME, &ts);
    localtime_r(&ts.tv_sec, &tm);
    strftime(tbuf, sizeof(tbuf), "%H:%M:%S", &tm);
    fprintf(out, "%s.%03ld %s[%d] %s %s:%d: ", tbuf, (long)(ts.tv_nsec / 1000000), g_tag,
            (int)getpid(), names[level], file, line);
    va_start(ap, fmt);
    vfprintf(out, fmt, ap);
    va_end(ap);
    fputc('\n', out);
    fflush(out);
}
