// Only for the simulator and the tests.
#pragma once
#include "hue.h"

void fake_hue_start(void); // As on the first day: three lights, and two more to find
void fake_hue_state(int id, enum hue_state state);
