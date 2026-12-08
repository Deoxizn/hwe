#include "shell.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "log.h"
#include "hwe_spawn.h"
#include "strutil.h"

/* Prefer the first hexciri-shell on PATH, then the session Hexciri tree. */
static const char *shell_command(void) {
    static char resolved[PATH_MAX];
    const char *path = getenv("PATH");
    if (path) {
        const char *cursor = path;
        while (*cursor) {
            const char *end = strchr(cursor, ':');
            size_t len = end ? (size_t)(end - cursor) : strlen(cursor);
            char candidate[PATH_MAX];
            if (len > 0 && len < sizeof(candidate)) {
                snprintf(candidate, sizeof(candidate), "%.*s/hexciri-shell", (int)len, cursor);
                if (access(candidate, X_OK) == 0) {
                    snprintf(resolved, sizeof(resolved), "%s", candidate);
                    return resolved;
                }
            }
            cursor = end ? end + 1 : cursor + len;
        }
    }
    {
        const char *hexciri = getenv("HEXCIRI_PATH");
        if (hexciri && *hexciri) {
            snprintf(resolved, sizeof(resolved), "%s/bin/hexciri-shell", hexciri);
            if (access(resolved, X_OK) == 0) {
                return resolved;
            }
        }
    }
    return "hexciri-shell";
}

static bool is_ascii_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

bool hwed_shell_reply_accepted(const char *reply) {
    const char *start;
    const char *end;
    size_t len;
    if (!reply) {
        return true;
    }
    start = reply;
    while (*start && is_ascii_space(*start)) {
        start++;
    }
    end = start + strlen(start);
    while (end > start && is_ascii_space(end[-1])) {
        end--;
    }
    len = (size_t)(end - start);
    return len == 0 || (len == 2 && memcmp(start, "ok", 2) == 0);
}

int hwed_shell_plugin_set(bool enabled) {
    char log[4096];
    const char *command = shell_command();
    char *argv[] = { (char *)command, "shell", "setPluginEnabled", "hexciri.background",
                     (char *)(enabled ? "true" : "false"), NULL };
    char *suspend[] = { (char *)command, "background", "setSuspended",
                        (char *)(enabled ? "false" : "true"), NULL };
    /* hexciri-shell gives the shell 2 seconds to answer by default. A shell
     * that is still starting, as at login, can take longer to switch a
     * plugin, so let it use most of the time this call waits for it. */
    setenv("HEXCIRI_SHELL_IPC_TIMEOUT", "4s", 0);
    /* Prevent any fallback to qs ipc from blocking on qtengine/xdg-desktop-portal. */
    setenv("QT_QPA_PLATFORMTHEME", "", 1);
    setenv("QT_NO_XDG_DESKTOP_PORTAL", "1", 1);
    if (hwe_spawn_capture(command, suspend, log, sizeof(log), 5000) == 0) {
        HWE_INFO("shell background %s", enabled ? "enabled" : "disabled");
        return 0;
    }
    /* setPluginEnabled prints "unknown" and exits 0 if the shell's plugin scan
     * has not registered hexciri.background yet, so check stdout too. */
    if (hwe_spawn_capture(command, argv, log, sizeof(log), 5000) != 0 ||
        !hwed_shell_reply_accepted(log)) {
        hwe_trim(log);
        HWE_WARN("shell background %s failed: %s", enabled ? "enable" : "disable",
                 log[0] ? log : "command failed");
        return -1;
    }
    HWE_INFO("shell background %s", enabled ? "enabled" : "disabled");
    return 0;
}
