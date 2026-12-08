#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "common_ipc.h"
#include "config.h"
#include "display_state.h"
#include "json.h"
#include "hwe_spawn.h"
#include "daemon.h"
#include "supervisor.h"
#include "transcode.h"
#include "watch.h"
#include "xdg.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

/* File-watch callbacks are not part of these isolated lifecycle tests. */
hwed_app_t *hwed_app_get(void) { return NULL; }
void hwed_app_on_background_changed(const char *path) { (void)path; }

static char root[PATH_MAX];
static int groups;

static void path_for(char *out, size_t n, const char *relative) {
    CHECK(snprintf(out, n, "%s/%s", root, relative) < (int)n);
}

static void put(const char *relative, const char *text) {
    char path[PATH_MAX];
    path_for(path, sizeof(path), relative);
    FILE *f = fopen(path, "w");
    CHECK(f);
    CHECK(fputs(text, f) >= 0);
    CHECK(fclose(f) == 0);
}

static void directory(const char *relative) {
    char path[PATH_MAX];
    path_for(path, sizeof(path), relative);
    CHECK(hwe_mkdir_p(path) == 0);
}

static double seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void test_json(void) {
    const char *filename = "/tmp/a\"b\\c\n雪.mp4";
    char *quoted = hwe_json_quote(filename);
    CHECK(quoted);
    yyjson_doc *doc = yyjson_read(quoted, strlen(quoted), 0);
    CHECK(doc);
    CHECK(yyjson_equals_str(yyjson_doc_get_root(doc), filename));
    CHECK(hwe_json_path(yyjson_doc_get_root(doc)));
    yyjson_doc_free(doc);
    free(quoted);
    CHECK(hwe_json_ok("{\"status\":\"ok\",\"path\":\"error\"}"));
    CHECK(!hwe_json_ok("{\"status\":\"error\",\"message\":\"ok\"}"));
    CHECK(!hwe_json_ok("[]"));
    doc = yyjson_read("\"x\\u0000.png\"", strlen("\"x\\u0000.png\""), 0);
    CHECK(doc && !hwe_json_path(yyjson_doc_get_root(doc)));
    yyjson_doc_free(doc);
    groups++;
}

static void test_ipc(void) {
    int fds[2];
    char line[32];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    CHECK(hwe_ipc_send_line(fds[0], "{\"cmd\":\"status\"}") == 0);
    CHECK(hwe_ipc_recv_line(fds[1], line, sizeof(line)) == 0);
    CHECK(strcmp(line, "{\"cmd\":\"status\"}") == 0);
    CHECK(write(fds[0], "truncated", 9) == 9);
    shutdown(fds[0], SHUT_WR);
    CHECK(hwe_ipc_recv_line(fds[1], line, sizeof(line)) < 0);
    close(fds[0]); close(fds[1]);
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    char oversized[1025];
    memset(oversized, 'x', sizeof(oversized) - 1);
    oversized[sizeof(oversized) - 1] = '\0';
    CHECK(hwe_ipc_send_line(fds[0], oversized) == 0);
    CHECK(hwe_ipc_recv_line(fds[1], line, 4) < 0);
    CHECK(errno == EMSGSIZE);
    CHECK(send(fds[0], "next\n", 5, MSG_NOSIGNAL) < 0);
    close(fds[0]); close(fds[1]);

    /* Each fragment must share the same reply deadline. */
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    pid_t child = fork();
    CHECK(child >= 0);
    if (child == 0) {
        close(fds[1]);
        for (int i = 0; i < 20; i++) {
            if (send(fds[0], "x", 1, MSG_NOSIGNAL) != 1) break;
            usleep(20000);
        }
        close(fds[0]);
        _exit(0);
    }
    close(fds[0]);
    double start = seconds();
    CHECK(hwe_ipc_recv_line_timeout(fds[1], line, sizeof(line), 100) < 0);
    CHECK(errno == ETIMEDOUT && seconds() - start < 0.35);
    close(fds[1]);
    CHECK(waitpid(child, NULL, 0) == child);

    char long_path[200];
    memset(long_path, 'x', sizeof(long_path) - 1);
    long_path[sizeof(long_path) - 1] = '\0';
    CHECK(hwe_ipc_connect(long_path) < 0 && errno == ENAMETOOLONG);
    CHECK(hwe_ipc_listen(long_path) < 0 && errno == ENAMETOOLONG);

    char sock[PATH_MAX];
    path_for(sock, sizeof(sock), "test.sock");
    hwe_ipc_server_t *srv = hwe_ipc_server_new(sock);
    CHECK(srv);
    CHECK(!hwe_ipc_server_new(sock));
    int client = hwe_ipc_connect(sock);
    CHECK(client >= 0);
    int peer = hwe_ipc_server_accept(srv);
    CHECK(peer >= 0);
    CHECK(hwe_ipc_send_line(client, "hello") == 0);
    CHECK(hwe_ipc_recv_line(peer, line, sizeof(line)) == 0);
    close(peer); close(client);
    hwe_ipc_server_free(srv);
    CHECK(access(sock, F_OK) < 0);
    groups++;
}

static void test_display_state(void) {
    const char *setting = getenv("HWE_DRM_DPMS");
    char *saved = setting ? strdup(setting) : NULL;
    CHECK(!setting || saved);
    CHECK(unsetenv("HWE_DRM_DPMS") == 0);
    directory("drm/card0-eDP-1");
    char drm[PATH_MAX];
    path_for(drm, sizeof(drm), "drm");
    CHECK(hwe_drm_all_off(drm) == -1);
    put("drm/card0-eDP-1/status", "connected\n");
    CHECK(hwe_drm_all_off(drm) == -1);
    put("drm/card0-eDP-1/dpms", "On\n");
    CHECK(hwe_drm_all_off(drm) == 0);
    put("drm/card0-eDP-1/dpms", "Off\n");
    CHECK(hwe_drm_all_off(drm) == 1);
    CHECK(hwe_drm_connector_state(drm, "eDP-1") == 1);
    CHECK(setenv("HWE_DRM_DPMS", "0", 1) == 0);
    CHECK(!hwe_drm_dpms_enabled());
    CHECK(hwe_drm_all_off(drm) == -1);
    CHECK(hwe_drm_connector_state(drm, "eDP-1") == -1);
    CHECK(setenv("HWE_DRM_DPMS", "1", 1) == 0);
    CHECK(hwe_drm_dpms_enabled() && hwe_drm_all_off(drm) == 1);
    directory("drm/card0-DP-1");
    put("drm/card0-DP-1/status", "connected\n");
    CHECK(hwe_drm_all_off(drm) == -1);
    put("drm/card0-DP-1/dpms", "On\n");
    CHECK(hwe_drm_all_off(drm) == 0);
    put("drm/card0-DP-1/status", "disconnected\n");
    CHECK(hwe_drm_all_off(drm) == 1);

    directory("drm/card1-eDP-1");
    put("drm/card1-eDP-1/status", "connected\n");
    put("drm/card1-eDP-1/dpms", "On\n");
    CHECK(hwe_drm_all_off(drm) == 0);
    CHECK(hwe_drm_connector_state(drm, "eDP-1") == -1);
    put("drm/card1-eDP-1/status", "disconnected\n");
    CHECK(hwe_drm_connector_state(drm, "eDP-1") == 1);
    {
        /* Cached connector fds track DPMS changes via pread, re-scan on
         * disconnect or revalidation, and release cleanly on disable. */
        hwe_drm_connector_t conn = {0};
        CHECK(hwe_drm_connector_state_cached(drm, "eDP-1", &conn, 1000) == 1);
        CHECK(conn.status_fd_plus1 > 0 && conn.dpms_fd_plus1 > 0);
        put("drm/card0-eDP-1/dpms", "On\n");
        CHECK(hwe_drm_connector_state_cached(drm, "eDP-1", &conn, 1050) == 0);
        put("drm/card0-eDP-1/dpms", "Off\n");
        CHECK(hwe_drm_connector_state_cached(drm, "eDP-1", &conn, 1100) == 1);
        /* A second GPU connecting the same name is detected on revalidation. */
        put("drm/card1-eDP-1/status", "connected\n");
        CHECK(hwe_drm_connector_state_cached(drm, "eDP-1", &conn, 3500) == -1);
        CHECK(conn.status_fd_plus1 == 0 && conn.dpms_fd_plus1 == 0);
        put("drm/card1-eDP-1/status", "disconnected\n");
        CHECK(hwe_drm_connector_state_cached(drm, "eDP-1", &conn, 6000) == 1);
        CHECK(conn.status_fd_plus1 > 0 && conn.dpms_fd_plus1 > 0);
        /* Disconnecting the cached connector re-scans immediately. */
        put("drm/card0-eDP-1/status", "disconnected\n");
        CHECK(hwe_drm_connector_state_cached(drm, "eDP-1", &conn, 6050) == -1);
        CHECK(conn.status_fd_plus1 == 0 && conn.dpms_fd_plus1 == 0);
        put("drm/card0-eDP-1/status", "connected\n");
        CHECK(hwe_drm_connector_state_cached(drm, "eDP-1", &conn, 9000) == 1);
        CHECK(setenv("HWE_DRM_DPMS", "0", 1) == 0);
        CHECK(hwe_drm_connector_state_cached(drm, "eDP-1", &conn, 9050) == -1);
        CHECK(conn.status_fd_plus1 == 0 && conn.dpms_fd_plus1 == 0);
        hwe_drm_connector_close(&conn);
    }
    if (saved) CHECK(setenv("HWE_DRM_DPMS", saved, 1) == 0);
    else CHECK(unsetenv("HWE_DRM_DPMS") == 0);
    free(saved);

    const char *monitors = "[{\"activeWorkspace\":{\"id\":1},\"dpmsStatus\":true}]";
    CHECK(!hwe_outputs_covered("[{\"workspace\":{\"id\":2},\"fullscreen\":2}]", monitors, true));
    CHECK(hwe_outputs_covered("[{\"workspace\":{\"id\":1},\"fullscreen\":2}]", monitors, true));
    CHECK(!hwe_outputs_covered("[{\"workspace\":{\"id\":1},\"fullscreen\":1}]", monitors, true));
    CHECK(!hwe_outputs_covered("[{\"workspace\":{\"id\":1},\"hidden\":true}]", monitors, false));
    CHECK(hwe_outputs_covered("[{\"workspace\":{\"id\":1}}]", monitors, false));
    monitors = "[{\"activeWorkspace\":{\"id\":1}},{\"activeWorkspace\":{\"id\":2}}]";
    CHECK(!hwe_outputs_covered("[{\"workspace\":{\"id\":1},\"fullscreen\":2}]", monitors, true));
    CHECK(!hwe_outputs_covered("[]", "[]", false));
    {
        const char *named =
            "[{\"name\":\"eDP-1\",\"activeWorkspace\":{\"id\":1}},"
            "{\"name\":\"DP-1\",\"activeWorkspace\":{\"id\":2}}]";
        const char *both =
            "[{\"workspace\":{\"id\":1},\"fullscreen\":2},"
            "{\"workspace\":{\"id\":2},\"fullscreen\":2}]";
        const char *one_json = "[{\"workspace\":{\"id\":1},\"fullscreen\":2}]";
        const char *none_json = "[{\"workspace\":{\"id\":9},\"fullscreen\":2}]";
        yyjson_doc *m = yyjson_read(named, strlen(named), 0);
        yyjson_doc *one = yyjson_read(one_json, strlen(one_json), 0);
        char list[128];
        CHECK(m && one);
        CHECK(hwe_outputs_covered_list(one, m, true, list, sizeof(list)));
        CHECK(strcmp(list, "eDP-1") == 0);
        yyjson_doc_free(one);
        one = yyjson_read(both, strlen(both), 0);
        CHECK(one && hwe_outputs_covered_list(one, m, true, list, sizeof(list)));
        CHECK(strcmp(list, "eDP-1,DP-1") == 0);
        yyjson_doc_free(one);
        one = yyjson_read(none_json, strlen(none_json), 0);
        CHECK(one && !hwe_outputs_covered_list(one, m, true, list, sizeof(list)));
        CHECK(list[0] == '\0');
        yyjson_doc_free(one);
        yyjson_doc_free(m);
    }
    groups++;
}

static void test_symlink(void) {
    char input[PATH_MAX], resolved[PATH_MAX];
    directory("hexciri/current");
    put("file\"\\\n.png", "image");
    path_for(input, sizeof(input), "file\"\\\n.png");
    CHECK(hwed_watch_set_current(input) == 0);
    CHECK(hwed_watch_resolve_current(resolved, sizeof(resolved)) == 0);
    CHECK(strcmp(input, resolved) == 0);
    CHECK(hwed_watch_set_current("/does/not/exist.mp4") < 0);
    CHECK(hwed_watch_resolve_current(resolved, sizeof(resolved)) == 0);
    CHECK(strcmp(input, resolved) == 0);
    CHECK(hwed_watch_set_current(root) < 0);
    char link[PATH_MAX];
    CHECK(hwe_hexciri_background_link(link, sizeof(link)) == 0);
    CHECK(unlink(link) == 0);
    CHECK(symlink("../../missing.png", link) == 0);
    CHECK(hwed_watch_resolve_current(resolved, sizeof(resolved)) < 0);
    CHECK(unlink(link) == 0);
    CHECK(symlink("../../file\"\\\n.png", link) == 0);
    CHECK(hwed_watch_resolve_current(resolved, sizeof(resolved)) == 0);
    CHECK(!strcmp(input, resolved));
    CHECK(hwed_watch_resolve_current(resolved, 4) < 0);
    groups++;
}

static void await_start(const char *marker) {
    double deadline = seconds() + 5;
    while (access(marker, F_OK) != 0 && seconds() < deadline) usleep(1000);
    CHECK(access(marker, F_OK) == 0);
}

static void no_parts(void) {
    char cache[PATH_MAX];
    CHECK(hwe_transcode_cache_dir(cache, sizeof(cache)) == 0);
    DIR *dir = opendir(cache);
    CHECK(dir);
    struct dirent *ent;
    while ((ent = readdir(dir))) CHECK(!strstr(ent->d_name, ".part-"));
    closedir(dir);
}

static void test_jobs(void) {
    char input[PATH_MAX], target[PATH_MAX], marker[PATH_MAX];
    put("input.gif", "source");
    path_for(input, sizeof(input), "input.gif");
    path_for(marker, sizeof(marker), "started");
    CHECK(setenv("HWE_TEST_FFMPEG_STARTED", marker, 1) == 0);
    CHECK(hwed_transcode_gif_path(input, 20, 20, 640, 360, target, sizeof(target)) == 0);
    CHECK(setenv("HWE_TEST_FFMPEG_MODE", "wait", 1) == 0);
    hwed_async_job_t *job = hwed_async_gif(input, 20, 20, 640, 360);
    CHECK(job);
    await_start(marker);
    CHECK(!hwed_transcode_file_ready(target));
    double start = seconds();
    hwed_async_job_free(job);
    CHECK(seconds() - start < 2);
    CHECK(!hwed_transcode_file_ready(target));
    no_parts();

    unlink(marker);
    CHECK(setenv("HWE_TEST_FFMPEG_MODE", "ok", 1) == 0);
    job = hwed_async_gif(input, 20, 20, 640, 360);
    CHECK(job);
    struct hwed_supervisor *supervisor = hwed_supervisor_new(NULL);
    CHECK(supervisor);
    struct pollfd pfd = {.fd = hwed_async_job_fd(job), .events = POLLIN};
    double deadline = seconds() + 5;
    while (poll(&pfd, 1, 1) == 0 && seconds() < deadline) hwed_supervisor_reap(supervisor);
    CHECK(pfd.revents & POLLIN);
    struct hwed_async_result result;
    CHECK(hwed_async_job_finish(job, &result) == 0 && result.ok);
    CHECK(strcmp(result.out, target) == 0 && hwed_transcode_file_ready(target));
    hwed_async_job_free(job);
    hwed_supervisor_free(supervisor);
    no_parts();

    CHECK(unlink(target) == 0);
    CHECK(setenv("HWE_TEST_FFMPEG_MODE", "fail", 1) == 0);
    job = hwed_async_gif(input, 20, 20, 640, 360);
    CHECK(job);
    pfd = (struct pollfd){.fd = hwed_async_job_fd(job), .events = POLLIN};
    CHECK(poll(&pfd, 1, 5000) == 1);
    CHECK(hwed_async_job_finish(job, &result) == 0 && !result.ok);
    hwed_async_job_free(job);
    CHECK(!hwed_transcode_file_ready(target));
    no_parts();
    CHECK(setenv("HWE_TEST_FFMPEG_MODE", "large", 1) == 0);
    hwed_transcode_set_cache_limit(1);
    CHECK(hwed_transcode_gif(input, 20, 20, 640, 360, target, sizeof(target)) == 0);
    CHECK(hwed_transcode_file_ready(target));
    char poster[PATH_MAX];
    CHECK(hwed_transcode_poster(target, poster, sizeof(poster)) == 0);
    CHECK(hwed_transcode_file_ready(poster) && hwed_transcode_file_ready(target));
    hwed_transcode_set_cache_limit(512);
    CHECK(unsetenv("HWE_TEST_FFMPEG_MODE") == 0);
    groups++;
}

static void test_spawn(void) {
    char out[64];
    char *argv[] = {"sh", "-c", "exec 1>&- 2>&-; sleep 0.2; exit 7", NULL};
    double start = seconds();
    CHECK(hwe_spawn_capture("sh", argv, out, sizeof(out), 2000) < 0);
    CHECK(seconds() - start < 1);
    char *slow[] = {"sleep", "5", NULL};
    start = seconds();
    CHECK(hwe_spawn_capture("sleep", slow, out, sizeof(out), 100) < 0);
    CHECK(seconds() - start < 1);
    groups++;
}

static void test_abandoned_cache_files(void) {
    const char *old = "hwe/gif/abandoned.part-ABCDEF.mp4";
    const char *fresh = "hwe/gif/active.part-ABCDEF.mp4";
    char path[PATH_MAX];
    put(old, "incomplete");
    put(fresh, "active");
    path_for(path, sizeof(path), old);
    struct timespec times[2] = {{.tv_sec = time(NULL) - 86401}, {.tv_sec = time(NULL) - 86401}};
    CHECK(utimensat(AT_FDCWD, path, times, 0) == 0);
    hwed_transcode_cleanup_cache();
    CHECK(access(path, F_OK) != 0);
    path_for(path, sizeof(path), fresh);
    CHECK(access(path, F_OK) == 0);
    CHECK(unlink(path) == 0);
    groups++;
}

static void test_config_errors(void) {
    put("config.toml", "[pause]\nfullscreen=false\n[transcode]\ngif_fps=99999999999999999999999999999\n");
    char path[PATH_MAX];
    path_for(path, sizeof(path), "config.toml");
    hwe_config_t config;
    hwe_config_defaults(&config);
    CHECK(hwe_config_load(&config, path) < 0);
    CHECK(config.pause_fullscreen);
    put("config.toml", "[pause]\nfullscreen=flase\n");
    CHECK(hwe_config_load(&config, path) < 0);
    CHECK(config.pause_fullscreen);
    put("config.toml", "[pause]\nblocklist = [\"a#b\", 'c,d', \"quote\\\"name\"] # comment\n");
    CHECK(hwe_config_load(&config, path) == 0);
    CHECK(config.blocklist_count == 3);
    CHECK(!strcmp(config.blocklist[0], "a#b") && !strcmp(config.blocklist[1], "c,d"));
    CHECK(!strcmp(config.blocklist[2], "quote\"name"));
    const char *invalid[] = {
        "[pause]\nblocklist = [\"a\" \"b\"]\n",
        "[pause]\nblocklist = [\"a\",,\"b\"]\n",
        "[pause]\nblocklist = [\"unclosed]\n",
        "[pause]\nblocklist = [a,b,c,d,e,f,g,h,i,j,k,l,m,n,o,p,q]\n",
        "[pause]\nblocklist = [\"abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijkl\"]\n",
        "[pause\nfullscreen = false\n",
        "[pause]\nfullscreen false\n",
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        put("config.toml", invalid[i]);
        CHECK(hwe_config_load(&config, path) < 0);
        CHECK(config.blocklist_count == 3 && !strcmp(config.blocklist[0], "a#b"));
    }
    groups++;
}

int main(int argc, char **argv) {
    CHECK(argc == 2);
    snprintf(root, sizeof(root), "/tmp/hwe-regression-XXXXXX");
    CHECK(mkdtemp(root));
    CHECK(setenv("XDG_CACHE_HOME", root, 1) == 0);
    CHECK(setenv("XDG_STATE_HOME", root, 1) == 0);
    directory("bin");
    char binary[PATH_MAX], fake[PATH_MAX], *path = NULL;
    CHECK(realpath(argv[1], binary));
    path_for(fake, sizeof(fake), "bin/ffmpeg");
    CHECK(symlink(binary, fake) == 0);
    CHECK(asprintf(&path, "%s/bin:%s", root, getenv("PATH")) > 0);
    CHECK(setenv("PATH", path, 1) == 0);
    free(path);
    test_json();
    test_ipc();
    test_display_state();
    test_symlink();
    test_jobs();
    test_abandoned_cache_files();
    test_spawn();
    test_config_errors();
    char *remove[] = {"rm", "-rf", "--", root, NULL}, log[256];
    CHECK(hwe_spawn_capture("rm", remove, log, sizeof(log), 2000) == 0);
    printf("%d regression groups passed\n", groups);
    return 0;
}
