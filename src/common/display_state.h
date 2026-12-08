#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <unistd.h>

struct yyjson_doc;

/* Cached sysfs fds for one DRM connector. Zero-initialized state is closed
 * (descriptors are stored as fd + 1). */
typedef struct hwe_drm_connector {
    int status_fd_plus1;
    int dpms_fd_plus1;
    int64_t resolved_ms;
} hwe_drm_connector_t;

static inline void hwe_drm_connector_close(hwe_drm_connector_t *conn) {
    if (!conn) return;
    if (conn->status_fd_plus1 > 0) {
        close(conn->status_fd_plus1 - 1);
        conn->status_fd_plus1 = 0;
    }
    if (conn->dpms_fd_plus1 > 0) {
        close(conn->dpms_fd_plus1 - 1);
        conn->dpms_fd_plus1 = 0;
    }
    conn->resolved_ms = 0;
}

bool hwe_drm_dpms_enabled(void);
/* Return -1 when connector data cannot establish the power state. */
int hwe_drm_all_off(const char *root);
int hwe_drm_connector_state(const char *root, const char *name);
int hwe_drm_connector_state_cached(const char *root, const char *name,
                                   hwe_drm_connector_t *conn, int64_t now_ms);
bool hwe_outputs_covered(const char *clients, const char *monitors, bool fullscreen_only);
bool hwe_outputs_covered_docs(struct yyjson_doc *clients, struct yyjson_doc *monitors,
                              bool fullscreen_only);
bool hwe_outputs_covered_list(struct yyjson_doc *clients, struct yyjson_doc *monitors,
                              bool fullscreen_only, char *out, size_t out_len);
