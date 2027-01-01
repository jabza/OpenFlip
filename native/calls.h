// The call screen. It covers everything else for as long as there is a call.
#pragma once
#include "keys.h"
#include <stdbool.h>
#include <stdint.h>

enum call { IDLE, RINGING, CONNECTED };
enum call calls_state(void);
bool calls_key(enum handset_key key, int64_t now);
void calls_draw(bool closed, int64_t now);
int64_t calls_next(int64_t now); // For the running time, or APP_IDLE
bool calls_tick(int64_t now);    // Starts and stops the ringing. True to draw again.
