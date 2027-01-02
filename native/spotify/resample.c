#include "resample.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

// Each new sample is a sum over its neighbours, weighted with a sinc under a
// Kaiser window. There's one set of weights for each place between two samples.
enum { TAPS = 48, MOST_TAPS = 192 };
struct resampler {
    int up, down, taps;     // up new samples for down old ones
    int phase, at, filled;  // at: the first frame of the next sum
    float *weights;
    float frames[(MOST_TAPS + RESAMPLE_IN) * 2];
};

static double bessel(double x)
{
    double sum = 1, term = 1;
    for (int k = 1; k < 40; ++k) sum += term *= (x / (2 * k)) * (x / (2 * k));
    return sum;
}

struct resampler *resampler_new(int rate)
{
    if (rate < 8000 || rate > 192000) return NULL;
    int a = OUT_RATE, b = rate;
    while (b) { int rest = a % b; a = b; b = rest; }
    struct resampler *r = calloc(1, sizeof *r);
    if (!r) return NULL;
    r->up = OUT_RATE / a;
    r->down = rate / a;
    if (r->up == 1 && r->down == 1) return r;
    // Above half of the lower rate there's nothing to keep.
    double cut = rate > OUT_RATE ? (double)OUT_RATE / rate : 1, pi = acos(-1);
    r->taps = (int)(TAPS / cut + 7) & ~7;
    if (r->taps > MOST_TAPS) r->taps = MOST_TAPS;
    cut *= 0.93;
    r->weights = malloc(sizeof *r->weights * (size_t)r->up * (size_t)r->taps);
    if (!r->weights) return free(r), NULL;
    for (int p = 0; p < r->up; ++p) {
        float *w = r->weights + p * r->taps;
        double sum = 0;
        for (int i = 0; i < r->taps; ++i) {
            double x = i - (r->taps / 2 - 1) - (double)p / r->up, t = 2 * x / r->taps;
            double sinc = x == 0 ? 1 : sin(pi * cut * x) / (pi * cut * x);
            w[i] = t * t < 1 ? (float)(sinc * bessel(8 * sqrt(1 - t * t))) : 0;
            sum += w[i];
        }
        for (int i = 0; i < r->taps; ++i) w[i] /= (float)sum;
    }
    resampler_reset(r);
    return r;
}

void resampler_free(struct resampler *r)
{
    if (!r) return;
    free(r->weights);
    free(r);
}

void resampler_reset(struct resampler *r)
{
    // Silence comes first, so that the first sum has all of its neighbours.
    r->phase = r->at = 0;
    r->filled = r->taps ? r->taps / 2 - 1 : 0;
    memset(r->frames, 0, sizeof r->frames);
}

int resampler_needs(const struct resampler *r, int out)
{
    if (!r->taps) return out > RESAMPLE_IN ? RESAMPLE_IN : out;
    long last = r->at + ((long)(out - 1) * r->down + r->phase) / r->up + r->taps;
    long need = last - r->filled;
    return out < 1 || need < 0 ? 0 : need > RESAMPLE_IN ? RESAMPLE_IN : (int)need;
}

int resampler_run(struct resampler *r, const float *in, int frames, float *out, int max)
{
    if (!r->taps) {
        memcpy(out, in, sizeof *out * 2 * (size_t)frames);
        return frames;
    }
    memcpy(r->frames + 2 * r->filled, in, sizeof *in * 2 * (size_t)frames);
    r->filled += frames;
    int n = 0;
    while (n < max && r->at + r->taps <= r->filled) {
        const float *w = r->weights + r->phase * r->taps, *f = r->frames + 2 * r->at;
        float left = 0, right = 0;
        for (int i = 0; i < r->taps; ++i) {
            left += w[i] * f[2 * i];
            right += w[i] * f[2 * i + 1];
        }
        out[2 * n] = left;
        out[2 * n++ + 1] = right;
        r->phase += r->down;
        r->at += r->phase / r->up;
        r->phase %= r->up;
    }
    r->filled -= r->at;
    memmove(r->frames, r->frames + 2 * r->at, sizeof *r->frames * 2 * (size_t)r->filled);
    r->at = 0;
    return n;
}
