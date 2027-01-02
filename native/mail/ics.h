// What calendars and invitations are written in (iCalendar, RFC 5545). Here
// it's read, changed and made. Times are in seconds, and for whole days it's
// midnight in UTC.
#pragma once
#include "mime.h"
#include <stdbool.h>
#include <stdint.h>

enum { ICS_NO_REMINDER = -1 };
struct ics_event {
    int64_t which;          // When the event was meant to be. Tells the times of one that repeats apart.
    int64_t start, end;
    bool all_day, repeats;
    int remind;             // Minutes before the start, after it if it's negative, or ICS_NO_REMINDER
    char title[160], place[160];
};
// The owner's time zone, for new events and for times without a zone.
struct ics_zone { char rule[64], name[48]; };  // "CET-1CEST,M3.5.0,M10.5.0/3", "Europe/Berlin"

typedef void ics_found(void *ctx, const struct ics_event *event);
struct ics_series { char uid[256]; int reply; };  // The reply is this person's, as in enum mail_reply.
// The one event in this text, and if it repeats then each of its times that touches
// the span. Not those that this person declined. False if there's nothing to read.
bool ics_times(const char *source, const char *me, int64_t from, int64_t to, struct ics_series *series, ics_found *found, void *ctx);

// An invitation in a mail
struct ics_invite {
    struct ics_event event;
    bool request, cancelled;
    int reply;              // As in enum mail_reply
    char uid[256], organiser[96];
};
bool ics_invite(const char *source, const char *me, struct ics_invite *out);
// The answer to it, for a mail to the organiser.
bool ics_answer(struct text *out, const char *source, const char *me, const char *name, int reply, int64_t now);

// Changes to an event in a calendar. False if it isn't possible.
bool ics_reply(struct text *out, const char *source, const char *me, int reply, int64_t now);
bool ics_without(struct text *out, const char *source, int64_t which, int64_t now);
// Repeat is as in native/events.h. One that repeats already can't be changed.
bool ics_change(struct text *out, const char *source, const struct ics_event *to, int repeat, int64_t now);
bool ics_make(struct text *out, const struct ics_event *event, int repeat, const char *uid, const struct ics_zone *zone, int64_t now);
