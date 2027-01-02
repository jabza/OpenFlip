#define _POSIX_C_SOURCE 200809L
// A card that nobody hears, for the PC and the tests. It takes as long as a real one.
#include "sound.h"
#include <time.h>

bool sound_fake_missing;
static int64_t put, heard, since;
static bool open, hold;

static int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static void pass(void)
{
    int64_t now = now_ms();
    if (open && !hold && !sound_fake_missing) heard += (now - since) * (SOUND_RATE / 1000);
    if (heard > put) heard = put;
    since = now;
}
bool sound_open(void)
{
    if (!open) put = heard = 0;
    hold = open && hold;
    open = true;
    since = now_ms();
    return true;
}
void sound_close(void) { open = false; }
int sound_room(void) { pass(); return (int)(SOUND_ROOM - (put - heard)); }
void sound_put(const int16_t *samples, int count) { (void)samples; pass(); put += count; }
void sound_hold(bool on) { pass(); hold = on; }
void sound_drop(void) { put = heard = 0; since = now_ms(); }
int64_t sound_heard(void) { pass(); return heard; }
bool sound_works(void) { return !sound_fake_missing; }
