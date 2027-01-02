// For the files that end in -test.c. They press keys on the real screens over
// the simulated phone. Only the PC build and the emulator have them.
#pragma once
#include "os.h"
#include "os-test.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #expr); exit(1); } } while (0)

// Draws and returns a hash of the pixels. Fails on an empty or a flooded screen.
unsigned frame(const struct phone *s, const char *name, int64_t now);
// u d l r, o for OK, b Back, e End, c Call, < and > the softkeys, * # and digits.
void press(struct phone *s, const char *keys, int64_t now);
// Lets time pass as the shell would, in steps of a tenth of a second.
int64_t wait_ms(struct phone *s, int64_t now, int ms);
int64_t hold_ms(struct phone *s, enum handset_key arrow, int ms, int64_t now);
bool ring(struct phone *s, const char *number, int64_t now);
void end_calls(struct phone *s, int64_t now);

void notices_test(void);
void wake_test(void);
void alarms_test(void);
void timer_test(void);
void clock_test(void);
void calculator_test(void);
void calendar_test(void);
void calls_test(void);
void messages_test(void);
void hue_test(void);
void mail_test(void);
void spotify_test(void);
__attribute__((weak)) void media_test(void); // Not with real files
void cellular_test(void);
void trains_test(void);
__attribute__((weak)) void track_test(void); // Not with real files
void zone_hint_test(void);
void words_test(void);
