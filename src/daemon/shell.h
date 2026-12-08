#pragma once

#include <stdbool.h>

/* Enable or disable the Hexciri shell background plugin. Returns 0 when the
 * shell accepted the change. */
int hwed_shell_plugin_set(bool enabled);

/* Reports whether a shell plugin command reply indicates acceptance (empty
 * output or "ok" after trimming ASCII whitespace). */
bool hwed_shell_reply_accepted(const char *reply);
