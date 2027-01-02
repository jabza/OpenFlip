// A countdown that goes on without its screen. For os.c.
#pragma once
#include <stdint.h>

struct ui_row;
void timer_row(struct ui_row *out, int64_t now); // What Clock's list says about it

void timer_load(void);
void timer_tick(int64_t now);
int64_t timer_next(int64_t now);
