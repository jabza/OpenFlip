// Only for the simulator and the tests.
#pragma once
#include <stdbool.h>
#include <stdint.h>

void fake_update_start(const char *version);
bool fake_update_tick(int64_t now); // True while there is progress to draw
