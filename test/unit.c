#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "config.h"
#include "shell.h"
#include "strutil.h"
#include "xdg.h"

static int failures = 0;

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg);                                    \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static void test_kind(void) {
    CHECK(hwe_kind_from_path("a.mp4") == HWE_KIND_VIDEO, "mp4 is video");
    CHECK(hwe_kind_from_path("A.MP4") == HWE_KIND_VIDEO, "MP4 is video");
    CHECK(hwe_kind_from_path("a.webm") == HWE_KIND_VIDEO, "webm is video");
    CHECK(hwe_kind_from_path("a.mkv") == HWE_KIND_VIDEO, "mkv is video");
    CHECK(hwe_kind_from_path("a.mov") == HWE_KIND_VIDEO, "mov is video");
    CHECK(hwe_kind_from_path("a.avi") == HWE_KIND_VIDEO, "avi is video");
    CHECK(hwe_kind_from_path("a.m4v") == HWE_KIND_VIDEO, "m4v is video");
    CHECK(hwe_kind_from_path("a.mpeg") == HWE_KIND_VIDEO, "mpeg is video");
    CHECK(hwe_kind_from_path("a.mpg") == HWE_KIND_VIDEO, "mpg is video");
    CHECK(hwe_kind_from_path("a.ts") == HWE_KIND_VIDEO, "ts is video");
    CHECK(hwe_kind_from_path("a.m2ts") == HWE_KIND_VIDEO, "m2ts is video");
    CHECK(hwe_kind_from_path("a.mts") == HWE_KIND_VIDEO, "mts is video");
    CHECK(hwe_kind_from_path("a.wmv") == HWE_KIND_VIDEO, "wmv is video");
    CHECK(hwe_kind_from_path("a.asf") == HWE_KIND_VIDEO, "asf is video");
    CHECK(hwe_kind_from_path("a.flv") == HWE_KIND_VIDEO, "flv is video");
    CHECK(hwe_kind_from_path("a.f4v") == HWE_KIND_VIDEO, "f4v is video");
    CHECK(hwe_kind_from_path("a.ogv") == HWE_KIND_VIDEO, "ogv is video");
    CHECK(hwe_kind_from_path("a.3gp") == HWE_KIND_VIDEO, "3gp is video");
    CHECK(hwe_kind_from_path("a.3g2") == HWE_KIND_VIDEO, "3g2 is video");
    CHECK(hwe_kind_from_path("a.apng") == HWE_KIND_VIDEO, "apng is video");
    CHECK(hwe_kind_from_path("a.TS") == HWE_KIND_VIDEO, "TS is video");
    CHECK(hwe_kind_from_path("a.gif") == HWE_KIND_GIF, "gif is gif");
    CHECK(hwe_kind_from_path("a.GIF") == HWE_KIND_GIF, "GIF is gif");
    CHECK(hwe_kind_from_path("a.png") == HWE_KIND_STILL, "png is still");
    CHECK(hwe_kind_from_path("a.jpg") == HWE_KIND_STILL, "jpg is still");
    CHECK(hwe_kind_from_path("a.webp") == HWE_KIND_STILL, "webp is still");
    CHECK(hwe_kind_from_path("a.avif") == HWE_KIND_STILL, "avif is still");
    CHECK(hwe_kind_from_path("a.txt") == HWE_KIND_UNKNOWN, "txt is unknown");
    CHECK(hwe_kind_from_path("") == HWE_KIND_UNKNOWN, "empty is unknown");
    CHECK(hwe_kind_from_path(NULL) == HWE_KIND_UNKNOWN, "null is unknown");
    CHECK(strcmp(hwe_kind_to_string(HWE_KIND_VIDEO), "video") == 0, "kind video string");
    CHECK(strcmp(hwe_kind_to_string(HWE_KIND_GIF), "gif") == 0, "kind gif string");
    CHECK(strcmp(hwe_kind_to_string(HWE_KIND_STILL), "still") == 0, "kind still string");
}

static void test_trim(void) {
    char a[] = "  hello  ";
    char b[] = "x";
    char c[] = "   ";
    hwe_trim(a);
    hwe_trim(b);
    hwe_trim(c);
    CHECK(strcmp(a, "hello") == 0, "trim spaces");
    CHECK(strcmp(b, "x") == 0, "trim single");
    CHECK(strcmp(c, "") == 0, "trim all");
}

static void test_config_defaults(void) {
    hwe_config_t cfg;
    hwe_config_defaults(&cfg);
    CHECK(cfg.pause_fullscreen, "default pause fullscreen");
    CHECK(!cfg.pause_occupied_workspace, "default do not pause occupied");
    CHECK(!cfg.battery_poster, "default no battery poster");
    CHECK(strcmp(cfg.battery_mode, "play") == 0, "default battery mode");
    CHECK(cfg.gif_fps == 20, "default gif fps");
    CHECK(cfg.gif_crf == 20, "default gif crf");
    CHECK(cfg.cache_max_mb == 512, "default cache budget");
    CHECK(cfg.fade_ms == 250, "default fade");
}

static void test_config_multiline(void) {
    char path[] = "/tmp/hwe-config-multiline-XXXXXX";
    int fd = mkstemp(path);
    hwe_config_t cfg;
    FILE *f;
    CHECK(fd >= 0, "mkstemp");
    f = fdopen(fd, "w");
    fprintf(f, "[pause]\nblocklist = [\n  \"obs\",\n  'steam',\n]\n"
               "[transcode]\ncache_max_mb = 128\n"
               "[unknown]\nkey = 1\n");
    fclose(f);
    hwe_config_defaults(&cfg);
    CHECK(hwe_config_load(&cfg, path) == 0, "multiline config loads");
    CHECK(cfg.blocklist_count == 2, "multiline blocklist count");
    CHECK(strcmp(cfg.blocklist[0], "obs") == 0, "multiline blocklist 0");
    CHECK(strcmp(cfg.blocklist[1], "steam") == 0, "multiline blocklist 1");
    CHECK(cfg.cache_max_mb == 128, "cache budget parsed");
    unlink(path);
}

static void test_config_load(void) {
    char path[] = "/tmp/hwe-config-test-XXXXXX";
    int fd = mkstemp(path);
    hwe_config_t cfg;
    FILE *f;
    CHECK(fd >= 0, "mkstemp");
    f = fdopen(fd, "w");
    fprintf(f, "# comment\n[pause]\nfullscreen = false\noccupied_workspace = no\n"
               "battery_poster = false\nbattery_mode = \"pause\"\n"
               "blocklist = [obs, steam]\n[transcode]\ngif_fps = 15\ngif_crf = 23\n"
               "[render]\nfade_ms = 100\n");
    fclose(f);
    hwe_config_defaults(&cfg);
    CHECK(hwe_config_load(&cfg, path) == 0, "config load");
    CHECK(!cfg.pause_fullscreen, "parse fullscreen false");
    CHECK(!cfg.pause_occupied_workspace, "parse occupied false");
    CHECK(!cfg.battery_poster, "parse battery poster false");
    CHECK(strcmp(cfg.battery_mode, "pause") == 0, "parse battery mode");
    CHECK(cfg.gif_fps == 15, "parse gif fps");
    CHECK(cfg.gif_crf == 23, "parse gif crf");
    CHECK(cfg.fade_ms == 100, "parse fade");
    CHECK(cfg.blocklist_count == 2, "parse blocklist count");
    CHECK(strcmp(cfg.blocklist[0], "obs") == 0, "parse blocklist 0");
    CHECK(strcmp(cfg.blocklist[1], "steam") == 0, "parse blocklist 1");
    unlink(path);
}

static void test_theme_loop_for(void) {
    char dir[] = "/tmp/hwe-loop-test-XXXXXX", path[512], loop[512];
    FILE *f;
    CHECK(mkdtemp(dir) != NULL, "mkdtemp");
    snprintf(path, sizeof(path), "%s/loops", dir);
    mkdir(path, 0700);
    snprintf(path, sizeof(path), "%s/loops/road.mp4", dir);
    f = fopen(path, "w");
    fclose(f);
    snprintf(path, sizeof(path), "%s/road.webp", dir);
    CHECK(hwe_theme_loop_for(path, loop, sizeof(loop)) == 0, "a still finds its loop");
    snprintf(path, sizeof(path), "%s/loops/road.mp4", dir);
    CHECK(strcmp(loop, path) == 0, "the loop is loops/<stem>.mp4 beside the still");
    snprintf(path, sizeof(path), "%s/sky.webp", dir);
    CHECK(hwe_theme_loop_for(path, loop, sizeof(loop)) != 0, "a still without a loop finds none");
    snprintf(path, sizeof(path), "%s/loops/road.mp4", dir);
    unlink(path);
    snprintf(path, sizeof(path), "%s/loops", dir);
    rmdir(path);
    rmdir(dir);
}

static void test_shell_reply_accepted(void) {
    CHECK(hwed_shell_reply_accepted("ok"), "ok is accepted");
    CHECK(hwed_shell_reply_accepted("ok\n"), "ok with newline is accepted");
    CHECK(hwed_shell_reply_accepted(" ok \r\n"), "ok with whitespace is accepted");
    CHECK(hwed_shell_reply_accepted(""), "empty reply is accepted");
    CHECK(hwed_shell_reply_accepted(NULL), "null reply is accepted");
    CHECK(!hwed_shell_reply_accepted("unknown"), "unknown is rejected");
    CHECK(!hwed_shell_reply_accepted("unknown\n"), "unknown with newline is rejected");
    CHECK(!hwed_shell_reply_accepted("error"), "error is rejected");
}

int main(void) {
    test_kind();
    test_trim();
    test_config_defaults();
    test_config_load();
    test_config_multiline();
    test_theme_loop_for();
    test_shell_reply_accepted();
    if (failures == 0) {
        printf("all unit tests passed\n");
        return 0;
    }
    printf("%d failures\n", failures);
    return 1;
}
