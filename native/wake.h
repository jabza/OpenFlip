// One wake time for everybody who needs the phone at a certain moment. Each
// user keeps its own, and the earliest goes to wake_at().
#pragma once
#include <stdint.h>

enum wake_who { WAKE_ALARMS, WAKE_TIMER, WAKE_CALENDAR, WAKE_USERS };
void wake_want(enum wake_who who, int64_t wall_ms); // 0 for not at all
