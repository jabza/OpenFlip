// Times as the lists show them. All times are wall clock in ms.
#pragma once
#include <stdint.h>
#include <time.h>

// "14:05" today, "Mon" within a week, then "28 Dec", and with the
// year once it's over. "" if either time is unknown.
void when_short(char *out, int size, int64_t when, int64_t today);
// "Today", "Yesterday", "Tomorrow", "Fri 01 Jan", or with the year if it's another one.
void when_day(char *out, int size, int64_t when, int64_t today);
// Time of day in the owner's 12 or 24 hours.
void when_time(char *out, int size, int64_t when);
void when_clock(char *out, int size, int hour, int minute); // The same for 0 to 23 and 0 to 59
// Whole days from one local date to another. Negative for the past.
int when_days(int64_t from, int64_t to);
// "0:07", "12:34" or "1:02:03".
void when_length(char *out, int size, int seconds);

// "Fri 01 Jan", "01 Jan", "01 Jan 2027" or "Jan 2027", as the owner's language has it.
enum when_date { WHEN_DAY, WHEN_SHORT, WHEN_YEAR, WHEN_MONTH };
void when_date_text(char *out, int size, enum when_date form, const struct tm *date);
const char *when_weekday(int day);            // "Sun" for 0
const char *when_month(int month);            // "Jan" for 0

// A date as the number of its day. No clock change shifts it, so the same day
// next week is always 7 more. Only the year, month and day of the month count,
// and month 12 is January of the next year.
int when_number(const struct tm *date);
struct tm when_date(int number);              // With its weekday
int when_today(int64_t wall);                 // The local date at this moment
int64_t when_moment(int number, int minute);  // And back, from a local time of day
