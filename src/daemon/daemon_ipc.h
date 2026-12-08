#pragma once
#include <poll.h>

struct hwed_ipc;

struct hwed_ipc *hwed_ipc_new(const char *socket_path);
void hwed_ipc_free(struct hwed_ipc *ipc);
int hwed_ipc_fd(struct hwed_ipc *ipc);
void hwed_ipc_accept(struct hwed_ipc *ipc);
void hwed_ipc_poll_clients(struct hwed_ipc *ipc);
int hwed_ipc_pollfds(struct hwed_ipc *ipc, struct pollfd *fds);
