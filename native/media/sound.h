// Sound of Files on its way to the phone's mixer. sound.c plays it on a thread, and
// sound-fake.c only lets the time pass.
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { SOUND_RATE = 48000, SOUND_ROOM = SOUND_RATE * 2 }; // Samples of two channels. Two seconds wait at most
bool sound_open(void);
void sound_close(void);
int sound_room(void);                     // How many more it takes now
void sound_put(const int16_t *samples, int count); // No more than that
void sound_hold(bool hold);               // Silent at once, and later on from the same place
void sound_drop(void);                    // Forgets what wasn't heard, and counts from 0
int64_t sound_heard(void);                // Samples since then
bool sound_works(void);                   // False if there's no card, or it's stuck. It keeps trying
