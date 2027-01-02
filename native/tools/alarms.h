// Alarms that ring without their screen. For os.c, except for the clock.
#pragma once
#include <stdint.h>

struct ui_row;
void alarms_row(struct ui_row *out, int64_t now); // For Clock: when the next one rings

void alarms_load(void);
void alarms_tick(int64_t now);
int64_t alarms_next(int64_t now);
// Wall clock in ms, or 0 until it is set. A phone that lost it starts in 1970.
int64_t clock_now(int64_t now);
