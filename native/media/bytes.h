// Numbers in files from before 2007. Nothing in them is where it says it is, so each
// look at one is checked, and what is outside is zero.
#pragma once
#include "read.h"

struct bytes { const uint8_t *at; size_t size; };

static inline uint32_t get(struct bytes b, size_t at, int count)
{
    uint32_t value = 0;
    if (at > b.size || b.size - at < (size_t)count) return 0;
    for (int i = count; i--;) value = value << 8 | b.at[at + (size_t)i];
    return value;
}

static inline struct bytes part(struct bytes b, size_t at, size_t size)
{
    if (at > b.size) at = b.size;
    return (struct bytes){ b.at ? b.at + at : NULL, size < b.size - at ? size : b.size - at };
}
