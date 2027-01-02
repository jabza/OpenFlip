// Guesses the owner's city for the time zone from the mobile network, which only
// tells its country and how far its clock is from UTC.
#pragma once
#include <stdint.h>

int phone_zone_hint(void); // For SET_time_zone, or -1 when it isn't sure

// The same for a mobile country code, an offset in minutes and the time it's from.
int zone_hint(int country, int offset, int64_t wall_ms);
// Minutes from UTC at a time, by a rule such as "GMT0BST,M3.5.0/1,M10.5.0".
int zone_offset(const char *rule, int64_t wall_ms);
