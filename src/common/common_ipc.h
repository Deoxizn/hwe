#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <poll.h>
#include <stdint.h>

#define HWE_IPC_MAX_LINE 65536
#define HWE_IPC_VERSION 1
#define HWE_IPC_MAX_CLIENTS 16
#define HWE_IPC_CLIENT_IDLE_MS 120000
#define HWE_STILL_TIMEOUT_MS 30000

/* Shared, bounded JSON-line transport for the daemon and renderer. */
struct hwe_ipc_client {
    int fd;
    uint64_t generation;
    char buf[HWE_IPC_MAX_LINE];
    size_t len;
    int64_t active_ms;
    int64_t request_ms;
    char *output;
    size_t output_len;
    size_t output_sent;
};

typedef void (*hwe_ipc_handler)(void *context, struct hwe_ipc_client *client, const char *line);
int64_t hwe_ipc_now_ms(void);
void hwe_ipc_client_open(struct hwe_ipc_client *c, int fd);
void hwe_ipc_client_close(struct hwe_ipc_client *c);
short hwe_ipc_client_events(const struct hwe_ipc_client *c);
void hwe_ipc_client_send(struct hwe_ipc_client *c, const char *line);
void hwe_ipc_client_poll(struct hwe_ipc_client *c, int64_t now, hwe_ipc_handler handler,
                         void *context);

int hwe_ipc_listen(const char *path);
int hwe_ipc_connect(const char *path);
int hwe_ipc_set_timeout(int fd, int ms);

int hwe_ipc_send_line(int fd, const char *line);
int hwe_ipc_recv_line(int fd, char *buf, size_t len);
int hwe_ipc_recv_line_timeout(int fd, char *buf, size_t len, int timeout_ms);

typedef struct hwe_ipc_server hwe_ipc_server_t;

hwe_ipc_server_t *hwe_ipc_server_new(const char *path);
void hwe_ipc_server_free(hwe_ipc_server_t *srv);
int hwe_ipc_server_fd(hwe_ipc_server_t *srv);
int hwe_ipc_server_accept(hwe_ipc_server_t *srv);
