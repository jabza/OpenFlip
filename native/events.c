#include "events.h"
#include "lang.h"
#include "app.h"
#include "notices.h"
#include "pack.h"
#include "platform.h"
#include "settings.h"
#include "text.h"
#include "wake.h"
#include "when.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum { HEAD = offsetof(struct event, title) };
enum { EVENT = 'E', TOLD = 'T' };   // Kinds of records in the file
enum { A_MINUTE = 60000, A_DAY = 24*60*A_MINUTE };
_Static_assert(HEAD == 12, "events are saved as they are");
_Static_assert(EVENTS * (PACK_HEAD + sizeof(struct event)) < 60000, "the file stays below 64 KB");

static struct event events[EVENTS];
static int count = -1;
static uint32_t last_id;
static int64_t told;    // Every reminder up to this moment has been posted.
static int64_t due;     // The next one, or 0

static uint8_t file[PACK_FILE];

static void read_event(const struct pack *r)
{
    struct event e = {0};
    if (count == EVENTS || r->size <= HEAD || !memchr(r->body + HEAD, 0, (size_t)(r->size - HEAD))) return;
    memcpy(&e, r->body, HEAD);
    COPY(e.title, (const char *)r->body + HEAD);
    if (!e.id || e.day < FIRST_DAY || e.day > LAST_DAY || e.minute < ALL_DAY || e.minute >= 24*60 ||
        e.repeat >= REPEATS || e.remind >= REMINDS) return;
    if (e.id > last_id) last_id = e.id;
    events[count++] = e;
}

void events_load(void)
{
    int size = store_load("calendar", file, sizeof file), at = 0;
    struct pack r;
    count = 0;
    last_id = 0;
    told = 0;
    due = 1; // Look at all of them on the next tick.
    while (pack_next(file, size, &at, &r)) {
        if (r.kind == EVENT) read_event(&r);
        else if (r.kind == TOLD && r.size >= (int)sizeof told) memcpy(&told, r.body, sizeof told);
    }
}

static bool save(void)
{
    int size = pack_put(file, 0, TOLD, &told, sizeof told);
    for (int i = 0; i < count; ++i)
        size = pack_put(file, size, EVENT, &events[i], HEAD + (int)strlen(events[i].title) + 1);
    return store_save("calendar", file, size);
}

int event_count(void)
{
    if (count < 0) events_load();
    return count;
}
const struct event *event_at(int i) { return &events[i]; }

static struct event *find(uint32_t id)
{
    for (int i = 0; i < event_count(); ++i) if (events[i].id == id) return &events[i];
    return NULL;
}
const struct event *event_find(uint32_t id) { return find(id); }

int event_next(const struct event *e, int from)
{
    if (from <= e->day) return e->day;
    if (e->repeat == NEVER) return -1;
    if (e->repeat < MONTHLY) {
        int step = e->repeat == DAILY ? 1 : e->repeat == WEEKLY ? 7 : 14;
        return e->day + (from - e->day + step - 1) / step * step;
    }
    // The 31st and 29 February don't move to a day nearby. A month or a year
    // without the day is left out, so the date is always the one that was chosen.
    struct tm first = when_date(e->day), t = when_date(from);
    t.tm_mday = first.tm_mday;
    if (e->repeat == YEARLY) t.tm_mon = first.tm_mon;
    for (int day; (day = when_number(&t)) <= LAST_DAY; ++*(e->repeat == YEARLY ? &t.tm_year : &t.tm_mon))
        if (day >= from && when_date(day).tm_mday == t.tm_mday) return day;
    return -1;
}

// --- reminders ---
static int64_t reminder_at(const struct event *e, int day)
{
    static const int before[REMINDS] = { [TEN_MINUTES] = 10, [ONE_HOUR] = 60 };
    int minute = e->minute == ALL_DAY ? MORNING : e->minute;
    // A day before is at the same time of day, also when the clocks change.
    return when_moment(day - (e->remind == ONE_DAY), minute) - before[e->remind] * A_MINUTE;
}

static void post(const struct event *e, int day)
{
    struct notice n = { .tool = "calendar", .when = reminder_at(e, day) };
    char date[32], time[12];
    struct tm t = when_date(day);
    when_date_text(date, sizeof date, WHEN_DAY, &t);
    when_time(time, sizeof time, when_moment(day, e->minute));
    snprintf(n.key, sizeof n.key, "calendar%u", (unsigned)e->id);
    snprintf(n.text, sizeof n.text, e->minute == ALL_DAY ? "%s" : "%s, %s", date, time);
    snprintf(n.arg, sizeof n.arg, "%d %u", day, (unsigned)e->id);
    COPY(n.title, e->title);
    notice_post(&n);
}

// Posts what fell due since the last time and finds the next.
static void look(int64_t wall)
{
    // The clock can have been wrong. Don't wait for a time that was never real.
    if (told > wall) told = wall;
    int64_t from = told > wall - A_DAY ? told : wall - A_DAY;
    bool any = false;
    due = 0;
    for (int i = 0; i < count; ++i) {
        const struct event *e = &events[i];
        int missed = -1;
        if (e->remind == NO_REMINDER) continue;
        for (int day = event_next(e, when_today(from)); day >= 0; day = event_next(e, day + 1)) {
            int64_t at = reminder_at(e, day);
            if (at > wall) {
                if (!due || at < due) due = at;
                break;
            }
            if (at > from) missed = day;
        }
        if (missed < 0) continue;
        post(e, missed);
        any = true;
    }
    if (any) {
        alert_play(ALERT_MESSAGE);
        told = wall;
        save();
    }
    wake_want(WAKE_CALENDAR, due);
}

void events_tick(int64_t now)
{
    static int64_t seen;
    static int zone;
    int64_t wall = wall_clock(now);
    if (wall <= 0) return;
    // Another city or a clock that was set back changes what comes next.
    bool moved = zone != setting(SET_time_zone) || wall < seen - A_MINUTE;
    zone = setting(SET_time_zone);
    seen = wall;
    if (count < 0) events_load();
    if (moved || (due && wall >= due)) look(wall);
}

int64_t events_due(int64_t now)
{
    int64_t wall = wall_clock(now);
    return !due || wall <= 0 ? APP_IDLE : due > wall ? now + due - wall : now;
}

static bool changed(int64_t now)
{
    int64_t wall = wall_clock(now);
    if (wall > 0) {
        told = wall;
        look(wall);
    }
    return save();
}

bool event_save(struct event *e, int64_t now)
{
    events_tick(now); // What is due this very moment still comes.
    struct event *old = find(e->id);
    if (!old) {
        e->id = ++last_id;
        old = &events[count++];
    }
    *old = *e;
    return changed(now);
}

bool event_delete(uint32_t id, int64_t now)
{
    events_tick(now);
    struct event *e = find(id);
    if (!e) return true;
    char key[24];
    snprintf(key, sizeof key, "calendar%u", (unsigned)id);
    notice_clear(key);
    memmove(e, e + 1, (size_t)(&events[--count] - e) * sizeof *e);
    return changed(now);
}
