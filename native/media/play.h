// What plays: one sound or film of Files at a time. Sound goes on while other tools are
// open and the phone is closed. A call or an alarm pauses it.
//
// Nothing here waits. play.c asks openflip-media for sound and pictures ahead of
// time, and media/sound.c lets them be heard. media/fake.c pretends to do so.
#pragma once
#include "media.h"
#include <stdbool.h>
#include <stdint.h>

enum playing {
    PLAY_NOTHING, PLAY_OPENING, PLAY_ON, PLAY_PAUSED,
    PLAY_OVER,                            // It was the last one
    PLAY_FAILED
};
struct play_now {
    enum playing state;
    const char *path, *title, *by;        // As the file says. Else the title is its name, and the artist empty
    bool sound, film;                     // What it has
    bool wide;                            // Its picture is wider than tall
    bool song;                            // Short enough that one goes to the next rather than within it
    bool silent;                          // It has sound, but the phone can't play any now
    int place, count;                     // Of the songs in its folder
    enum media_state trouble;             // Why it failed. MEDIA_SHOWN if the file is something else
    int64_t length;                       // In ms, or 0 if nobody knows
    int w, h;                             // Of the picture or the cover, or 0
    const uint16_t *pixels;
};
const struct play_now *play_now(void);
int64_t play_position(void);              // In ms

// Begins. With `others` the songs of its folder follow, by name. Neither side of a cover
// is longer than that many pixels.
void play_open(const char *path, bool others, int cover);
void play_pause(bool pause);
void play_go(int64_t ms);
bool play_next(int way);                  // To another song. False if there's none
// How high a film may be. Across, one that is wider than tall is turned to the right.
void play_fit(int height, bool across);
void play_close(void);

// --- For the shell's loop ---

struct pollfd;
// True if there's something new to show. In the dark a film pauses.
bool play_update(int64_t now, bool dark);
int play_wait(struct pollfd *peer, int timeout, int64_t now);
// Each tick. Somebody calls or an alarm rings: it waits until that's over.
void play_hush(bool hush);
bool play_busy(void);                     // The phone has to stay awake
