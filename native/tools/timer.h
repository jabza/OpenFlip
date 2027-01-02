// A countdown that goes on without its screen. For os.c.
#pragma once
#include <stdint.h>

void timer_load(void);
void timer_tick(int64_t now);
int64_t timer_next(int64_t now);
