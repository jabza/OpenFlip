// A countdown that goes on without its screen. For os.c, except for the digits.
#pragma once
#include <stdint.h>

void timer_load(void);
void timer_tick(int64_t now);
int64_t timer_next(int64_t now);
// Large minutes and seconds, with the hours small in front if there are any.
// Returns the y below. The stopwatch looks the same.
int timer_digits(int y, int hours, int minutes, int seconds);
