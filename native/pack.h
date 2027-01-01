// Many small records in one file, for the calendar and the notes. Each carries
// its size and a checksum, so a damaged one is skipped and the others stay.
//
// The kind is a letter that says how the body is laid out. A reader skips the
// kinds it doesn't know. Give a new layout a new letter, or add to the end of
// an old one. That is all the versioning there is.
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum {
    PACK_FILE = 65535,  // Room for any file. Platform files stay below 64 KB.
    PACK_HEAD = 6,      // Bytes before each body
    PACK_BODY = 4096
};
struct pack { char kind; int size; const uint8_t *body; };
// Writes one record at `at` and returns where the next goes. The caller keeps
// room for PACK_HEAD + size bytes. The body may lie further on in the same file.
int pack_put(uint8_t *file, int at, char kind, const void *body, int size);
// The next good record from *at on, which then points behind it.
bool pack_next(const uint8_t *file, int size, int *at, struct pack *out);
