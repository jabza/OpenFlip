// What the shell and the picture process say to each other. Both are ours and
// come from one build, so these are plain structs. One packet is one message, and
// each question gets one answer. The process only ever gets open files, never a
// name, and the shell believes nothing in an answer that it hasn't checked.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define MEDIA_SOCKET "/run/openflip-media.sock"
// The shell owns this memory. Each slot has room for a whole screen in RGB565 or
// for a page's text. The process only writes to the slot it was given, and the
// shell only reads from it once the answer is there.
enum { MEDIA_SLOTS = 3, MEDIA_SLOT = 240 * 320 * 2, MEDIA_MEMORY = MEDIA_SLOTS * MEDIA_SLOT, MEDIA_PASSWORD = 64 };

enum media_what {
    MEDIA_HELLO,     // The first one. The descriptor beside it is the shared memory
    MEDIA_LOOK,      // Draw a part of a page
    MEDIA_TEXT,      // The words of a page as UTF-8
    MEDIA_THUMB_OF,  // The middle of a picture, w by h. Always with its file
    MEDIA_CODE       // The square code on a page, as of a train ticket, alone on white and as large as it gets
};
struct media_ask {
    uint32_t number;
    uint8_t what, slot;
    uint8_t turn;            // Quarter turns to the right
    uint8_t zoom;            // 1 fits into w by h, 2 is twice that
    int32_t page;            // From 0
    int32_t x, y, w, h;      // The part, in pixels of the page at this zoom
    char password[MEDIA_PASSWORD];
};
// A descriptor beside any of the last four is a new file, and the old one is closed.

enum media_result { MEDIA_OK, MEDIA_LOCKED, MEDIA_BROKEN, MEDIA_TOO_LARGE, MEDIA_STOPPED };
struct media_answer {
    uint32_t number;
    uint8_t result;
    uint8_t closer;          // More zoom shows more
    int32_t pages;
    int32_t width, height;   // All of the page at this zoom
    int32_t x, y;            // Where the part begins. Moved if it was outside
    int32_t w, h;            // What was drawn, in rows of w pixels
    int32_t text;            // Bytes, without a zero. For a code its fields a side, 0 if there is none
};
