#pragma once
#include <stdbool.h>
#include "yyjson.h"

/* The caller frees the returned JSON string. */
char *hwe_json_quote(const char *value);
bool hwe_json_ok(const char *reply);
bool hwe_json_path(yyjson_val *value);
