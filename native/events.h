// What the calendar keeps: events, when they repeat, and their reminders. The
// screens are in tools/calendar.c.
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { EVENTS = 400, ALL_DAY = -1 };
enum { FIRST_DAY = 730425, LAST_DAY = 766949 }; // 1 January 2000 and 31 December 2099
enum repeat { NEVER, DAILY, WEEKLY, TWO_WEEKS, MONTHLY, YEARLY, REPEATS };
enum remind { NO_REMINDER, AT_THE_TIME, TEN_MINUTES, ONE_HOUR, ONE_DAY, REMINDS };
enum { MORNING = 9*60 };      // When an event without a time reminds

// Saved as it is, up to the end of the title. Never change or move a field.
struct event {
    uint32_t id;              // 0 until it's saved
    int32_t day;              // The first one, as in when_number()
    int16_t minute;           // Of the local day, or ALL_DAY
    uint8_t repeat, remind;
    char title[61];
};

int event_count(void);
const struct event *event_at(int i);           // In no order
const struct event *event_find(uint32_t id);   // NULL if it's gone
// The first day from `from` on that it falls on, or -1.
int event_next(const struct event *e, int from);
// Adds it, or replaces the one with its id. A reminder that is already over
// stays silent. False if it's only in memory: it couldn't be written. New ones
// need event_count() < EVENTS.
bool event_save(struct event *e, int64_t now);
bool event_delete(uint32_t id, int64_t now);

// For os.c. Posts each reminder once. One that passed while the phone was off
// comes at the next start if it's less than a day old.
void events_tick(int64_t now);
int64_t events_due(int64_t now);
void events_load(void);       // The tick does this at the start
