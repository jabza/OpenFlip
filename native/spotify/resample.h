// Turns sound of any rate into the phone's 48 kHz, stereo. Most music is made for
// 44.1 kHz, and ALSA alone would only draw straight lines between its samples.
#pragma once

#include <stdbool.h>

enum { OUT_RATE = 48000, RESAMPLE_IN = 1024 };  // Frames that it takes at once
struct resampler;
struct resampler *resampler_new(int rate);      // NULL if it can't
void resampler_free(struct resampler *r);
void resampler_reset(struct resampler *r);      // Forgets what came before
// How many frames it needs for so many, at most RESAMPLE_IN.
int resampler_needs(const struct resampler *r, int out);
// Takes all of in and gives the number of frames in out, which has room for max.
int resampler_run(struct resampler *r, const float *in, int frames, float *out, int max);
