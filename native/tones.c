#include "tones.h"
#include "lang.h"
#include <math.h>
#include <string.h>

// A small speaker has little below 500 Hz, so melodies sit around the fifth
// to seventh octave.
enum voice { CHIP, BELL, WOOD, PHONE, BEEP };
struct tone {
    const char *name;
    enum voice voice;
    short step, pause;      // ms per step, and of silence after the last note
    const char *notes;      // "C5" or "F#6", then ":n" for n steps. "-" rests.
};
static const struct tone rings[RING_TONES] = {
    { N_("Classic"), PHONE, 400, 1900, "A5:1 -:1 A5:1" },
    { N_("Arcade"), CHIP, 90, 900, "E6 G6 E7 C7 D7 G7:3 -:2 E6 G6 E7 C7 D7 C7:3" },
    { N_("Morning"), BELL, 190, 1100, "G5 C6 E6 G6:2 E6 G6:3 A6 G6 E6 C6:2 D6:3" },
    { N_("Marble"), WOOD, 125, 900, "C6 E6 G6 B6 G6 E6 C6 E6 A5 C6 E6 A6 E6 C6 A5:2 F5 A5 C6 F6 C6 A5 G5 B5 D6 G6 D6 B5 C6:3" },
    { N_("Ode"), CHIP, 170, 1100, "E6 E6 F6 G6 G6 F6 E6 D6 C6 C6 D6 E6 E6:2 D6 D6:3" },
    { N_("Orbit"), BELL, 150, 1000, "D6 A6 F#6 A6 D7:2 A6:2 D6 B6 G6 B6 E7:2 B6:3" },
    { N_("Signal"), CHIP, 110, 1300, "B6 -:1 B6 -:1 B6:3 -:2 B6 -:1 B6 -:1 B6:3" },
    { N_("Rooftop"), WOOD, 140, 1000, "E6:2 B5 E6 F#6:2 G6 F#6 E6:2 D6 B5 A5:2 B5:3 -:1 E6:2 B5 E6 F#6:2 A6 G6 F#6 E6:4" },
};
static const struct tone messages[MESSAGE_TONES] = {
    { N_("Two notes"), BELL, 130, 500, "G6 C7:3" },
    { N_("Drop"), WOOD, 90, 400, "C7 G6 E6:3" },
    { N_("Chip"), CHIP, 70, 200, "C7 E7 G7:2" },
    { N_("Knock"), WOOD, 110, 300, "A5 A5 -:1 D6:2" },
    { N_("Glass"), BELL, 200, 700, "E7:3" },
    { N_("Short-short-long"), CHIP, 80, 250, "B6 -:1 B6 -:1 B6:3" },
};
static const struct tone alarms[ALARM_TONES] = {
    { N_("Beacon"), BEEP, 120, 700, "B6 -:1 B6 -:1 B6 -:1 B6" },
    { N_("Sunrise"), BELL, 320, 900, "C6 E6 G6 C7:2 G6 E7:4" },
    { N_("Cuckoo"), WOOD, 260, 800, "E6 C6:2 -:1 E6 C6:2" },
    { N_("Reveille"), CHIP, 110, 600, "G5 C6 E6 C6 G5 C6 E6:2 G5 C6 E6 C6 G6:3 E6 C6:3" },
};
static const struct tone click = { "Key", WOOD, 30, 30, "C7" };

const char *ring_tone_name(int i) { return rings[i].name; }
const char *message_tone_name(int i) { return messages[i].name; }
const char *alarm_tone_name(int i) { return alarms[i].name; }

static const struct tone *find(enum tone_kind kind, int i)
{
    switch (kind) {
    case TONE_RING: return &rings[i >= 0 && i < RING_TONES ? i : 0];
    case TONE_MESSAGE: return &messages[i >= 0 && i < MESSAGE_TONES ? i : 0];
    case TONE_ALARM: return &alarms[i >= 0 && i < ALARM_TONES ? i : 0];
    default: return &click;
    }
}

// Reads one note. Returns the steps it takes, or 0 at the end.
static int read_note(const char **at, float *hertz)
{
    static const signed char semitone[] = { 9, 11, 0, 2, 4, 5, 7 }; // from A
    const char *c = *at;
    while (*c == ' ') ++c;
    if (!*c) return 0;
    *hertz = 0;
    if (*c == '-') ++c;
    else {
        int key = semitone[*c++ - 'A'];
        if (*c == '#') { ++key; ++c; }
        key += 12 * (*c++ - '4') - 9; // from the A of 440 Hz
        *hertz = 440.0f * powf(2, key / 12.0f);
    }
    int steps = 1;
    if (*c == ':') { steps = c[1] - '0'; c += 2; }
    *at = c;
    return steps;
}

int tone_ms(enum tone_kind kind, int i)
{
    const struct tone *t = find(kind, i);
    const char *at = t->notes;
    float hertz;
    int steps = 0;
    for (int n; (n = read_note(&at, &hertz)); ) steps += n;
    return steps * t->step + t->pause;
}

// One cycle is a full turn of the phase. Returns about -1 to 1.
static float wave(enum voice voice, float turns, float seconds)
{
    const float two_pi = 6.2831853f;
    float x = two_pi * (turns - floorf(turns));
    switch (voice) {
    // A soft square: odd harmonics only, so it stays clear on a small speaker.
    case CHIP: return .80f*sinf(x) + .25f*sinf(3*x) + .12f*sinf(5*x);
    case BELL: return .72f*sinf(x) + .24f*sinf(2*x) * expf(-4*seconds) + .16f*sinf(4*x) * expf(-9*seconds);
    case WOOD: return .85f*sinf(x) + .28f*sinf(4*x) * expf(-28*seconds);
    case BEEP: return .82f*sinf(x) + .20f*sinf(3*x);
    // Two gongs that a clapper strikes 20 times a second.
    default: {
        float strike = seconds*20 - floorf(seconds*20);
        return (.5f*sinf(x) + .4f*sinf(1.27f*two_pi*turns) + .14f*sinf(2.9f*two_pi*turns)) * (1 - .6f*strike);
    } }
}

static float envelope(enum voice voice, float seconds, float length)
{
    static const float decay[] = { 2.2f, 3.2f, 8, 0, 0 };
    float attack = voice == PHONE ? .012f : .003f, release = voice == BELL ? .25f : .02f;
    float level = seconds < attack ? seconds / attack : 1;
    if (seconds > length) level *= 1 - (seconds - length) / release;
    return level > 0 ? level * expf(-decay[voice] * seconds) : 0;
}

void tone_render(enum tone_kind kind, int i, int16_t *out, int frames, int rate, int64_t position)
{
    const struct tone *t = find(kind, i);
    int64_t round = (int64_t)tone_ms(kind, i) * rate / 1000;
    while (frames > 0) {
        int64_t from = position % round;
        int n = round - from < frames ? (int)(round - from) : frames;
        // Each note adds its own part, so the tail of one may run into the next.
        float mix[256];
        if (n > 256) n = 256;
        memset(mix, 0, sizeof mix);
        const char *at = t->notes;
        float hertz;
        int64_t start = 0;
        for (int steps; (steps = read_note(&at, &hertz)); ) {
            int64_t length = (int64_t)steps * t->step * rate / 1000;
            float seconds = (float)length / rate;
            if (hertz && start < from + n && start + length + rate/4 > from)
                for (int k = start > from ? (int)(start - from) : 0; k < n; ++k) {
                    float s = (float)(from + k - start) / rate, level = envelope(t->voice, s, seconds);
                    if (level > 0) mix[k] += level * wave(t->voice, hertz * s, s);
                }
            start += length;
        }
        for (int k = 0; k < n; ++k) {
            float v = mix[k] * .8f;
            out[k] = (int16_t)(32000 * (v > 1 ? 1 : v < -1 ? -1 : v));
        }
        out += n;
        frames -= n;
        position += n;
    }
}
