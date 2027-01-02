// The emergency dialler behind the lock screen's SOS. It calls emergency numbers
// only and opens nothing else. APP_BACK returns to the lock.
#pragma once
#include "app.h"
void emergency_open(void);
enum app_action emergency_key(enum handset_key key, int64_t now);
void emergency_draw(void);
