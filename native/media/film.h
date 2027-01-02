// Sound, films and the pictures of phones that keep them as one frame of a film (HEIC).
// FFmpeg reads them. Everything here runs in openflip-media, without files or network.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { FILM_RATE = 48000 };                 // Two channels of 16 bits
struct film_facts {
    bool sound, sight;
    int64_t length;                         // ms, or 0 if it doesn't say
    int w, h;                               // Of its pictures, upright
    char title[64], by[64];
    const uint8_t *cover;                   // A picture file, such as of a record
    size_t cover_size;
};
// Once, while the program may still open files. Returns the phone's video decoder if it's
// wanted and there, or -1.
int film_begin(bool chip);
// From a file that's open. Anything else isn't touched. *stop ends what takes long.
bool film_open(int fd, int64_t size, const volatile int *stop, struct film_facts *facts);
void film_close(void);
// Goes to about this time, to a place where the pictures begin. Returns where that is.
int64_t film_go(int64_t to, bool onward);
// The next sound, and when its first sample plays. 0 at the end.
int film_hear(int16_t *out, int most, int64_t *when);
// The next picture that isn't over at `at`, as large as fits into w by h. False at the end.
bool film_see(uint16_t *out, int *w, int *h, int turn, int64_t at, int64_t *when);

bool film_by_chip(void);                    // Whether the phone's own decoder does the pictures

// A picture as red, green and blue bytes, upright, with at most so many on a side. free() it.
uint8_t *still_read(int fd, int64_t size, int most, const volatile int *stop, int *w, int *h);
