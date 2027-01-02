// The clock that the phone network tells. The radio, mobile data and roaming are
// kept by the phone service, and Settings asks it directly.
#pragma once
#include <stdbool.h>
#include <stdint.h>

bool cellular_tick(int64_t now); // True if it set the clock
