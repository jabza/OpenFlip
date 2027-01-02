// The phone's own sounds, as notes. Rendered when they play, so that nothing
// has to be decoded or stored. The order is saved by number: add at the end.
#pragma once
#include <stdint.h>

enum tone_kind { TONE_RING, TONE_MESSAGE, TONE_ALARM, TONE_KEY };
enum { RING_TONES = 8, MESSAGE_TONES = 6, ALARM_TONES = 4 };
const char *ring_tone_name(int i);
const char *message_tone_name(int i);
const char *alarm_tone_name(int i);

// How long one round takes, with the pause before a ring or alarm repeats.
int tone_ms(enum tone_kind kind, int i);
// Mono samples from the given position. It starts over after tone_ms(), so a
// caller that plays a message once stops there. Any chunk size gives the same.
void tone_render(enum tone_kind kind, int i, int16_t *out, int frames, int rate, int64_t position);
