#pragma once

#include <stdbool.h>

struct hwed_policy;

struct hwed_policy *hwed_policy_new(void);
void hwed_policy_free(struct hwed_policy *p);

void hwed_policy_recompute(struct hwed_policy *p);
bool hwed_policy_should_pause(struct hwed_policy *p);
bool hwed_policy_should_poster(struct hwed_policy *p);
bool hwed_policy_allows_feed(struct hwed_policy *p);
const char *hwed_policy_reason(struct hwed_policy *p);

void hwed_policy_set_blocklisted(struct hwed_policy *p, bool blocked);
void hwed_policy_set_manual_pause(struct hwed_policy *p, bool paused);
bool hwed_policy_manual_pause(struct hwed_policy *p);
void hwed_policy_set_idle_pause(struct hwed_policy *p, bool paused);
bool hwed_policy_idle_pause(struct hwed_policy *p);
