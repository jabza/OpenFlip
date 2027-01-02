// What the shell and the picture process say to each other. Both are ours and
// come from one build, so these are plain structs. One packet is one message, and
// each question gets one answer. The process only ever gets open files, never a
// name, and the shell believes nothing in an answer that it hasn't checked.
#pragma once
#include "kind.h"
#include <stdbool.h>
#include <stdint.h>

#define MEDIA_SOCKET "/run/openflip-media.sock"
#define MEDIA_FILM_SOCKET "/run/openflip-film.sock" // The same, and it may use the phone's video decoder
// The shell owns this memory. Each slot has room for a whole screen in RGB565 or
// for a page's text or an archive's names. The process only writes to the slot it was given, and the
// shell only reads from it once the answer is there.
enum { MEDIA_SLOTS = 3, MEDIA_SLOT = 240 * 320 * 2, MEDIA_MEMORY = MEDIA_SLOTS * MEDIA_SLOT, MEDIA_PASSWORD = 64 };

enum media_what {
    MEDIA_HELLO,     // The first one. The descriptor beside it is the shared memory
    MEDIA_LOOK,      // Draw a part of a page, or say what it is in text if it's that
    MEDIA_TEXT,      // The words of a page as UTF-8
    MEDIA_THUMB_OF,  // The middle of a picture, w by h. Always with its file
    MEDIA_TAKE,      // Write a file that is in the archive to the descriptor beside this
    MEDIA_LINES_OF,  // The lines of a page, each as x, y and height in thousandths of its width, and its words
    MEDIA_CODE,      // The square code on a page, as of a train ticket, alone on white and as large as it gets
    // Of sound and films, once they were looked at:
    MEDIA_GO,        // To x ms, or near it. y says that it's onward. Answers with x, where it is now
    MEDIA_HEAR,      // The next sound, room samples at most, and x, when the first one plays. None at the end
    MEDIA_SEE        // The next picture that isn't over at x ms, and x, when it's due. None at the end
};
enum { MEDIA_ACROSS = 4 };     // To the right, if it's a film that is wider than tall
struct media_ask {
    uint32_t number;
    uint8_t what, slot;
    uint8_t turn;            // Quarter turns to the right, or MEDIA_ACROSS
    uint8_t zoom;            // 1 fits into w by h, 2 is twice that
    uint8_t hint;            // enum media_hint
    uint8_t comma;           // The phone's language writes 1,5
    char language[6];        // "pl", for texts that don't say which letters they have
    int32_t page;            // From 0. To take: which of the archive's files
    int32_t x, y, w, h;      // The part, in pixels of the page at this zoom
    int32_t room;            // To take: kilobytes that it may have. To hear: samples. To look: a cover's longest side, or 0
    char password[MEDIA_PASSWORD];
};
// A descriptor beside a look, a text, a code or a thumb is a new file, and the old one is closed.

enum media_result { MEDIA_OK, MEDIA_LOCKED, MEDIA_BROKEN, MEDIA_TOO_LARGE, MEDIA_STOPPED, MEDIA_STRANGE };
struct media_answer {
    uint32_t number;
    uint8_t result;
    uint8_t closer;          // More zoom shows more
    uint8_t form;            // enum media_form
    uint8_t chip;            // The phone's own decoder does the film's pictures
    int32_t page, pages;     // Another page than that in the question, if its letters have a new size
    int32_t width, height;   // All of the page at this zoom
    int32_t x, y;            // Where the part begins. Moved if it was outside
    int32_t w, h;            // What was drawn, in rows of w pixels
    int32_t text;            // Bytes, without a zero. In a list each file has a line: number, tab, name.
                             // For a code its fields a side, 0 if there is none
    int32_t length;          // Of sound and films, in ms
    uint8_t sound, sight;    // What of both it has
    char title[48];          // Of a table, a song or a film
    char by[48];
};
