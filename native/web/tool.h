#pragma once

#include "../keys.h"
#include <stdint.h>

struct web_tool {
    const char *id, *name, *url, *host;
    const char *const *origins;
    const uint64_t *icon;
    enum handset_key search_key;
    const char *search_label, *search_url, *parameter;
};
