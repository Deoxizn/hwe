#include "policy.h"

#include <stdlib.h>
#include <string.h>

#include "daemon.h"
#include "hypr.h"
#include "log.h"
#include "power.h"

struct hwed_policy {
    bool paused;
    bool poster;
    char reason[128];
    bool blocklisted;
    bool manual_pause;
    bool idle_pause;
};

struct hwed_policy *hwed_policy_new(void) {
    struct hwed_policy *p = calloc(1, sizeof(*p));
    if (p) {
        snprintf(p->reason, sizeof(p->reason), "visible");
    }
    return p;
}

void hwed_policy_free(struct hwed_policy *p) {
    free(p);
}

void hwed_policy_recompute(struct hwed_policy *p) {
    hwed_app_t *app;
    bool pause = false;
    bool poster = false;
    const char *reason = "visible";
    if (!p) {
        return;
    }
    app = hwed_app_get();
    if (!app) {
        return;
    }
    if (p->manual_pause) {
        pause = true;
        reason = "manual";
        goto done;
    }
    if (hwed_power_sleeping(app->power)) {
        pause = true;
        reason = "sleep";
        goto done;
    }
    /* No output shows the wallpaper, so always-animate has nothing to show. */
    if (app->hypr && hwed_hypr_all_monitors_off(app->hypr)) {
        pause = true;
        reason = "dpms-off";
        goto done;
    }
    if (app->always_animate) {
        reason = "always-animate";
        goto done;
    }
    if (p->idle_pause) {
        pause = true;
        reason = "idle";
        goto done;
    }
    if ((app->power && hwed_power_locked(app->power)) ||
        (app->hypr && hwed_hypr_locked(app->hypr))) {
        pause = true;
        reason = "locked";
        goto done;
    }
    if (app->power && hwed_power_on_battery(app->power)) {
        bool want_poster = app->config.battery_poster ||
                           strcmp(app->config.battery_mode, "poster") == 0;
        if (want_poster) {
            pause = true;
            poster = true;
            reason = "battery";
            goto done;
        }
        if (strcmp(app->config.battery_mode, "pause") == 0) {
            pause = true;
            reason = "battery";
            goto done;
        }
    }
    if (p->blocklisted) {
        pause = true;
        reason = "blocklist";
        goto done;
    }
    if (app->hypr && app->config.pause_fullscreen && hwed_hypr_any_fullscreen(app->hypr)) {
        pause = true;
        reason = "fullscreen";
        goto done;
    }
    if (app->hypr && app->config.pause_occupied_workspace &&
        hwed_hypr_any_window_visible(app->hypr)) {
        pause = true;
        reason = "occupied";
        goto done;
    }
done:
    if (pause != p->paused || poster != p->poster || strcmp(reason, p->reason) != 0) {
        HWE_INFO("policy pause=%d poster=%d reason=%s", pause, poster, reason);
    }
    p->paused = pause;
    p->poster = poster;
    snprintf(p->reason, sizeof(p->reason), "%s", reason);
}

bool hwed_policy_should_pause(struct hwed_policy *p) {
    return p && p->paused;
}

bool hwed_policy_should_poster(struct hwed_policy *p) {
    return p && p->poster;
}

/* A lock feed bypasses desktop visibility, but preserves explicit pauses and
 * power-saving rules even when "locked" is the highest-priority reason. */
bool hwed_policy_allows_feed(struct hwed_policy *p) {
    hwed_app_t *app = hwed_app_get();
    if (!p || !app || p->manual_pause || hwed_power_sleeping(app->power) ||
        (app->hypr && hwed_hypr_all_monitors_off(app->hypr))) return false;
    if (app->always_animate) return true;
    bool battery_pause = hwed_power_on_battery(app->power) &&
                         (app->config.battery_poster ||
                          strcmp(app->config.battery_mode, "poster") == 0 ||
                          strcmp(app->config.battery_mode, "pause") == 0);
    return !p->idle_pause && !p->blocklisted && !battery_pause;
}

const char *hwed_policy_reason(struct hwed_policy *p) {
    return p ? p->reason : "";
}

void hwed_policy_set_blocklisted(struct hwed_policy *p, bool blocked) {
    if (p && p->blocklisted != blocked) {
        p->blocklisted = blocked;
        hwed_policy_recompute(p);
    }
}

void hwed_policy_set_manual_pause(struct hwed_policy *p, bool paused) {
    if (p) {
        p->manual_pause = paused;
    }
}

bool hwed_policy_manual_pause(struct hwed_policy *p) {
    return p && p->manual_pause;
}

void hwed_policy_set_idle_pause(struct hwed_policy *p, bool paused) {
    if (p) {
        p->idle_pause = paused;
    }
}

bool hwed_policy_idle_pause(struct hwed_policy *p) {
    return p && p->idle_pause;
}
