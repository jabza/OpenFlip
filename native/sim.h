// The SIM's own PIN, or its PUK and a new PIN. Asked for after the phone's lock
// and only on Home, so that it never covers what the owner is doing.
#pragma once
#include "keys.h"
#include <stdbool.h>
#include <stdint.h>

bool sim_tick(void);          // Follows the SIM. True to draw again.
bool sim_locked(void);        // Nothing but emergency calls until it's unlocked
bool sim_open(bool home);     // True while this page wants the screen
void sim_ask(void);           // Open it anywhere, also after Skip
bool sim_key(enum handset_key key);
void sim_draw(void);
