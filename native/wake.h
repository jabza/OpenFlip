// The phone has one wake time. Alarms, the timer, Calendar, a journey and Messages share it here.
#pragma once
#include <stdint.h>

enum wake_who { WAKE_ALARMS, WAKE_TIMER, WAKE_CALENDAR, WAKE_SYNCED, WAKE_TRAIN, WAKE_TALK, WAKE_USERS };
// When this tool next needs the phone awake, in wall clock ms, or 0 for never.
// Ask again once it has passed, or the others stay behind it.
void wake_want(enum wake_who who, int64_t wall_ms);
