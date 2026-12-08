#pragma once
#include <poll.h>
#include <stdbool.h>

struct hwe_render_ipc;

struct hwe_render_ipc *hwe_render_ipc_new(const char *socket_path);
void hwe_render_ipc_free(struct hwe_render_ipc *ipc);
int hwe_render_ipc_fd(struct hwe_render_ipc *ipc);
void hwe_render_ipc_accept(struct hwe_render_ipc *ipc);
void hwe_render_ipc_poll_clients(struct hwe_render_ipc *ipc);
int hwe_render_ipc_pollfds(struct hwe_render_ipc *ipc, struct pollfd *fds);
void hwe_render_ipc_poll_still(struct hwe_render_ipc *ipc);
/* False when an in-flight decode or resource failure requires a later retry. */
bool hwe_render_ipc_reload_still(struct hwe_render_ipc *ipc);
