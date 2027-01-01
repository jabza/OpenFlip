// Between Settings and the phone service: radio, mobile data, roaming, and the
// clock that the network tells.
//
// The service keeps what the owner chose and may have changed it itself, since an
// emergency call turns the radio on. So it's right, and Settings follow it. Only a
// change that the owner makes in Settings is sent. Nothing at the start is.
#pragma once
#include "settings.h"
#include <stdbool.h>
#include <stdint.h>

void cellular_setting(enum setting id, int value); // For the settings' listener
bool cellular_tick(int64_t now);                   // True if the screen changed
