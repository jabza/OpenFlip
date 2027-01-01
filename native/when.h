// Times as the lists show them. All times are wall clock in ms.
#pragma once
#include <stdint.h>

// "14:05" today, "Yesterday", "Mon" within a week, then "28 Dec", and with the
// year once it's over. "" if either time is unknown.
void when_short(char *out, int size, int64_t when, int64_t today);
// "Today", "Yesterday", "Tomorrow", "Fri 01 Jan", or with the year if it's another one.
void when_day(char *out, int size, int64_t when, int64_t today);
// Time of day in the owner's 12 or 24 hours.
void when_time(char *out, int size, int64_t when);
// Whole days from one local date to another. Negative for the past.
int when_days(int64_t from, int64_t to);
// "0:07", "12:34" or "1:02:03".
void when_length(char *out, int size, int seconds);
