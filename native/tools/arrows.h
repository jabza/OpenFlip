// Left and Right where something plays. Pressed they go to another song, or jump in
// what is long. Held they move the time in anything, faster and faster, and any length
// is through in about a quarter of a minute. So a song waits for a moment: is the key held?
#pragma once
#include "os.h"

enum { ARROWS_HELD_MS = 350, ARROWS_STEP_MS = 120, ARROWS_END_MS = 5000 };
struct arrows { enum handset_key key; unsigned press; int64_t skips, since, step; };

// The song that is due: -1 the one before, 1 the next one, 0 none
static inline int arrows_skip(struct arrows *a, int64_t now)
{
    if (!a->skips || now < a->skips) return 0;
    a->skips = 0;
    return a->key == HS_LEFT ? -1 : 1;
}

// Where a key goes from `at`, or -1 if it goes nowhere now. `jump` is 0 for a song.
// A key that is held only counts if it was pressed here. Right in a list opens the
// player too, and the press before may only have lit the screen.
static inline int64_t arrows_to(struct arrows *a, enum handset_key k, int64_t jump, int64_t at, int64_t whole, int64_t now)
{
    if (os_again) {
        if (k != a->key || os_press != a->press) return -1;
        int64_t held = now - a->since, most = jump ? jump : 10000;
        a->skips = 0;
        if (now - a->step < ARROWS_STEP_MS) return -1;
        jump = whole / (held < 1250 ? 400 : held < 2750 ? 200 : 100);
        if (held < 1250 && jump > most) jump = most;
        if (jump < 1000) jump = 1000;
    } else {
        a->key = k;
        a->press = os_press;
        a->since = now;
        a->skips = jump ? 0 : now + ARROWS_HELD_MS;
        if (!jump) return -1;
    }
    a->step = now;
    if (k == HS_LEFT) return at > jump ? at - jump : 0;
    // It waits before the end while the key is held, and doesn't go on to the next one.
    int64_t last = whole - ARROWS_END_MS;
    if (!whole || at + jump <= last) return at + jump;
    return os_again || at < last ? last > 0 ? last : 0 : -1;
}
