#pragma once

#include <stddef.h>

int hwe_xdg_runtime_dir(char *buf, size_t len);
int hwe_xdg_config_home(char *buf, size_t len);
int hwe_xdg_cache_home(char *buf, size_t len);
int hwe_xdg_state_home(char *buf, size_t len);
int hwe_home(char *buf, size_t len);

int hwe_socket_path_render(char *buf, size_t len);
int hwe_socket_path_daemon(char *buf, size_t len);
int hwe_socket_path_feed(char *buf, size_t len);
int hwe_socket_path_sibling(const char *socket_path, const char *name, char *buf, size_t len);
int hwe_config_path(char *buf, size_t len);
int hwe_transcode_cache_dir(char *buf, size_t len);
int hwe_hexciri_background_link(char *buf, size_t len);
/* The theme loop beside a still: dir/<stem>.<ext> plays dir/loops/<stem>.mp4
 * in its place, when that file exists. */
int hwe_theme_loop_for(const char *still, char *buf, size_t len);

int hwe_mkdir_p(const char *path);
