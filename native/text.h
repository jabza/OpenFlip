#pragma once
#include <string.h>

// Copies what fits and never cuts a UTF-8 character in half.
static inline void text_copy(char *to, size_t size, const char *from)
{
    size_t n = strlen(from);
    if (n >= size) {
        n = size - 1;
        while (n && (from[n] & 0xC0) == 0x80) --n;
    }
    memmove(to, from, n);
    to[n] = 0;
}
#define COPY(to, from) text_copy(to, sizeof (to), from)
