#define _GNU_SOURCE
#include "ics.h"
#include "mail.h"
#include "text.h"
#include <libical/ical.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

enum { DAY = 24*60*60, MOST = 3000, LONGEST = 366 * DAY };
#if ICAL_MAJOR_VERSION >= 4
#define SPAN const struct icaltime_span
#else
#define SPAN struct icaltime_span
#define icaldurationtype_as_seconds icaldurationtype_as_int
#define icalproperty_clone icalproperty_new_clone
#define icalcomponent_clone icalcomponent_new_clone
#endif

static icalcomponent *read_source(const char *source)
{
    icalerror_set_errors_are_fatal(false);
    icalcomponent *c = icalparser_parse_string(source);
    if (c && icalcomponent_isa(c) != ICAL_VCALENDAR_COMPONENT) {
        icalcomponent *inner = icalcomponent_get_first_component(c, ICAL_VCALENDAR_COMPONENT);
        if (!inner) return icalcomponent_free(c), NULL;
        icalcomponent_remove_component(c, inner);
        icalcomponent_free(c);
        c = inner;
    }
    return c;
}
static bool write_out(struct text *out, icalcomponent *c)
{
    char *made = icalcomponent_as_ical_string_r(c);
    if (made) text_put(out, made);
    free(made);
    return made && !out->bad;
}
#define EVENTS(c, e) (icalcomponent *e = icalcomponent_get_first_component(c, ICAL_VEVENT_COMPONENT); e; e = icalcomponent_get_next_component(c, ICAL_VEVENT_COMPONENT))

// --- times ---

static struct icaltimetype time_in(icalcomponent *e, icalproperty_kind kind)
{
    icalproperty *p = icalcomponent_get_first_property(e, kind);
    return p ? icalproperty_get_datetime_with_component(p, e) : icaltime_null_time();
}
static bool floating(struct icaltimetype t) { return !t.is_date && !t.zone; }
// A time without a zone is the owner's own.
static int64_t own(int64_t nominal)
{
    struct tm t;
    time_t when = (time_t)nominal;
    gmtime_r(&when, &t);
    t.tm_isdst = -1;
    return (int64_t)mktime(&t);
}
static int64_t seconds(struct icaltimetype t)
{
    int64_t nominal = (int64_t)icaltime_as_timet_with_zone(t, t.zone ? t.zone : icaltimezone_get_utc_timezone());
    return floating(t) ? own(nominal) : nominal;
}

static const char *person(icalproperty *p)
{
    const char *who = icalproperty_isa(p) == ICAL_ATTENDEE_PROPERTY ? icalproperty_get_attendee(p) : icalproperty_get_organizer(p);
    return !who ? "" : !strncasecmp(who, "mailto:", 7) ? who + 7 : who;
}
static icalproperty *attendee(icalcomponent *e, const char *me)
{
    for (icalproperty *p = icalcomponent_get_first_property(e, ICAL_ATTENDEE_PROPERTY); p; p = icalcomponent_get_next_property(e, ICAL_ATTENDEE_PROPERTY))
        if (!strcasecmp(person(p), me)) return p;
    return NULL;
}
static int reply_of(icalcomponent *e, const char *me)
{
    icalproperty *p = attendee(e, me);
    icalparameter *is = p ? icalproperty_get_first_parameter(p, ICAL_PARTSTAT_PARAMETER) : NULL;
    icalparameter_partstat state = is ? icalparameter_get_partstat(is) : ICAL_PARTSTAT_NEEDSACTION;
    return state == ICAL_PARTSTAT_ACCEPTED ? MAIL_YES : state == ICAL_PARTSTAT_TENTATIVE ? MAIL_MAYBE : state == ICAL_PARTSTAT_DECLINED ? MAIL_NO : MAIL_NO_REPLY;
}
static void set_reply(icalcomponent *e, const char *me, int reply)
{
    static const icalparameter_partstat states[] = { ICAL_PARTSTAT_NEEDSACTION, ICAL_PARTSTAT_ACCEPTED, ICAL_PARTSTAT_TENTATIVE, ICAL_PARTSTAT_DECLINED };
    icalproperty *p = attendee(e, me);
    if (!p) return;
    icalproperty_set_parameter(p, icalparameter_new_partstat(states[reply]));
    icalproperty_remove_parameter_by_kind(p, ICAL_RSVP_PARAMETER);
}

// The last one before the event. Mails that the server sends aren't ours.
static int reminder(icalcomponent *e, int64_t start)
{
    int best = ICS_NO_REMINDER;
    for (icalcomponent *a = icalcomponent_get_first_component(e, ICAL_VALARM_COMPONENT); a; a = icalcomponent_get_next_component(e, ICAL_VALARM_COMPONENT)) {
        icalproperty *what = icalcomponent_get_first_property(a, ICAL_ACTION_PROPERTY), *when = icalcomponent_get_first_property(a, ICAL_TRIGGER_PROPERTY);
        if (!when || (what && icalproperty_get_action(what) == ICAL_ACTION_EMAIL)) continue;
        struct icaltriggertype t = icalproperty_get_trigger(when);
        int64_t before = icaltime_is_null_time(t.time) ? -(int64_t)icaldurationtype_as_seconds(t.duration) : start - seconds(t.time);
        if (before < -2 * DAY || before > 60 * DAY) continue;
        int minutes = (int)(before / 60);
        if (minutes == ICS_NO_REMINDER) minutes = 0;
        if (best == ICS_NO_REMINDER || (best < 0) > (minutes < 0) || ((best < 0) == (minutes < 0) && minutes < best)) best = minutes;
    }
    return best;
}

static void describe(icalcomponent *e, struct ics_event *out)
{
    const char *title = icalcomponent_get_summary(e), *place = icalcomponent_get_location(e);
    COPY(out->title, title ? title : "");
    COPY(out->place, place ? place : "");
    for (char *c = out->title; *c; ++c) if ((unsigned char)*c < ' ') *c = ' ';
    for (char *c = out->place; *c; ++c) if ((unsigned char)*c < ' ') *c = ' ';
}
static bool span(icalcomponent *e, struct ics_event *out)
{
    struct icaltimetype start = icalcomponent_get_dtstart(e), end = icalcomponent_get_dtend(e);
    if (icaltime_is_null_time(start)) return false;
    out->all_day = start.is_date;
    out->which = out->start = seconds(start);
    out->end = icaltime_is_null_time(end) ? out->start : seconds(end);
    if (out->all_day && out->end < out->start + DAY) out->end = out->start + DAY;
    if (out->end < out->start) out->end = out->start;
    if (out->end > out->start + LONGEST) out->end = out->start + LONGEST;
    out->remind = reminder(e, out->start);
    return true;
}
static bool repeats(icalcomponent *e)
{
    return icalcomponent_get_first_property(e, ICAL_RRULE_PROPERTY) || icalcomponent_get_first_property(e, ICAL_RDATE_PROPERTY);
}

struct finding {
    struct ics_event event;
    int64_t from, to;
    bool floating;
    int64_t moved[100];      // Times with an entry of their own
    int moves, count;
    ics_found *found;
    void *ctx;
};
static void find(struct finding *f, int64_t start, int64_t which)
{
    struct ics_event e = f->event;
    e.end = start + (e.end - e.start);
    e.start = start;
    e.which = which;
    // One that takes no time at all still is at its time.
    if (f->count >= MOST || (e.repeats && (start >= f->to || (e.end <= f->from && start < f->from)))) return;
    ++f->count;
    f->found(f->ctx, &e);
}
static void each_time(icalcomponent *e, SPAN *s, void *ctx)
{
    (void)e;
    struct finding *f = ctx;
    int64_t start = f->floating ? own((int64_t)s->start) : (int64_t)s->start;
    for (int i = 0; i < f->moves; ++i) if (f->moved[i] == start) return;
    find(f, start, start);
}

bool ics_times(const char *source, const char *me, int64_t from, int64_t to, struct ics_series *series, ics_found *found, void *ctx)
{
    icalcomponent *c = read_source(source);
    if (!c) return false;
    struct finding *f = calloc(1, sizeof *f);
    bool any = false;
    *series = (struct ics_series){0};
    for EVENTS(c, e) {
        const char *name = icalcomponent_get_uid(e);
        if (name && !*series->uid) COPY(series->uid, name);
        if (!series->reply) series->reply = reply_of(e, me);
        any = true;
        struct icaltimetype meant = time_in(e, ICAL_RECURRENCEID_PROPERTY);
        if (f && !icaltime_is_null_time(meant) && f->moves < (int)(sizeof f->moved / sizeof *f->moved)) f->moved[f->moves++] = seconds(meant);
    }
    for EVENTS(c, e) {
        if (!f || icalcomponent_get_status(e) == ICAL_STATUS_CANCELLED || reply_of(e, me) == MAIL_NO) continue;
        f->event = (struct ics_event){0};
        f->from = from;
        f->to = to;
        f->found = found;
        f->ctx = ctx;
        if (!span(e, &f->event)) continue;
        describe(e, &f->event);
        struct icaltimetype meant = time_in(e, ICAL_RECURRENCEID_PROPERTY);
        bool moved = !icaltime_is_null_time(meant);
        f->event.repeats = moved || repeats(e);
        // Nobody's appointment is every minute. Working that out would take forever.
        icalproperty *rule = icalcomponent_get_first_property(e, ICAL_RRULE_PROPERTY);
        const char *says = rule ? icalproperty_get_value_as_string(rule) : NULL;
        bool flood = says && (strstr(says, "SECOND") || strstr(says, "MINUTE"));
        if (moved || flood || !repeats(e)) {
            find(f, f->event.start, moved ? seconds(meant) : f->event.start);
            continue;
        }
        struct icaltimetype start = icalcomponent_get_dtstart(e), first, last;
        f->floating = floating(start);
        int64_t length = f->event.end - f->event.start;
        first = icaltime_from_timet_with_zone((time_t)(from - length - DAY), 0, icaltimezone_get_utc_timezone());
        last = icaltime_from_timet_with_zone((time_t)(to + DAY), 0, icaltimezone_get_utc_timezone());
        icalcomponent_foreach_recurrence(e, first, last, each_time, f);
    }
    free(f);
    icalcomponent_free(c);
    return any;
}

// --- invitations ---

bool ics_invite(const char *source, const char *me, struct ics_invite *out)
{
    *out = (struct ics_invite){0};
    icalcomponent *c = read_source(source), *e = c ? icalcomponent_get_first_component(c, ICAL_VEVENT_COMPONENT) : NULL;
    bool good = e && span(e, &out->event);
    if (good) {
        icalproperty_method method = icalcomponent_get_method(c);
        icalproperty *by = icalcomponent_get_first_property(e, ICAL_ORGANIZER_PROPERTY);
        const char *uid = icalcomponent_get_uid(e);
        describe(e, &out->event);
        out->event.repeats = repeats(e);
        out->cancelled = method == ICAL_METHOD_CANCEL || icalcomponent_get_status(e) == ICAL_STATUS_CANCELLED;
        out->request = method == ICAL_METHOD_REQUEST;
        out->reply = reply_of(e, me);
        COPY(out->uid, uid ? uid : "");
        if (by) COPY(out->organiser, person(by));
        // An answer to an invitation of mine is for reading. The mail says it.
        good = out->request || out->cancelled || method == ICAL_METHOD_PUBLISH || method == ICAL_METHOD_NONE;
    }
    if (c) icalcomponent_free(c);
    return good;
}

static void stamp(icalcomponent *e, int64_t now)
{
    icalcomponent_set_dtstamp(e, icaltime_from_timet_with_zone((time_t)now, 0, icaltimezone_get_utc_timezone()));
}

bool ics_answer(struct text *out, const char *source, const char *me, const char *name, int reply, int64_t now)
{
    icalcomponent *c = read_source(source), *e = c ? icalcomponent_get_first_component(c, ICAL_VEVENT_COMPONENT) : NULL;
    bool good = false;
    if (e) {
        icalproperty *p = icalproperty_new_attendee("");
        char whom[120];
        snprintf(whom, sizeof whom, "mailto:%s", me);
        icalproperty_set_attendee(p, whom);
        if (*name) icalproperty_add_parameter(p, icalparameter_new_cn(name));
        // Only what says which event it is goes back.
        static const icalproperty_kind kept[] = { ICAL_UID_PROPERTY, ICAL_SEQUENCE_PROPERTY, ICAL_RECURRENCEID_PROPERTY, ICAL_DTSTART_PROPERTY, ICAL_DTEND_PROPERTY,
                                                  ICAL_DURATION_PROPERTY, ICAL_SUMMARY_PROPERTY, ICAL_ORGANIZER_PROPERTY };
        icalcomponent *answer = icalcomponent_new(ICAL_VEVENT_COMPONENT), *all = icalcomponent_new(ICAL_VCALENDAR_COMPONENT);
        for (size_t i = 0; i < sizeof kept / sizeof *kept; ++i) {
            icalproperty *old = icalcomponent_get_first_property(e, kept[i]);
            if (old) icalcomponent_add_property(answer, icalproperty_clone(old));
        }
        icalcomponent_add_property(answer, p);
        set_reply(answer, me, reply);
        stamp(answer, now);
        icalcomponent_add_property(all, icalproperty_new_prodid("-//OpenFlip//Mail//EN"));
        icalcomponent_add_property(all, icalproperty_new_version("2.0"));
        icalcomponent_add_property(all, icalproperty_new_method(ICAL_METHOD_REPLY));
        for (icalcomponent *z = icalcomponent_get_first_component(c, ICAL_VTIMEZONE_COMPONENT); z; z = icalcomponent_get_next_component(c, ICAL_VTIMEZONE_COMPONENT))
            icalcomponent_add_component(all, icalcomponent_clone(z));
        icalcomponent_add_component(all, answer);
        good = write_out(out, all);
        icalcomponent_free(all);
    }
    if (c) icalcomponent_free(c);
    return good;
}

// --- changes ---

bool ics_reply(struct text *out, const char *source, const char *me, int reply, int64_t now)
{
    icalcomponent *c = read_source(source);
    bool any = false;
    if (c) for EVENTS(c, e) {
        if (!attendee(e, me)) continue;
        set_reply(e, me, reply);
        stamp(e, now);
        any = true;
    }
    any = any && write_out(out, c);
    if (c) icalcomponent_free(c);
    return any;
}

static void drop(icalcomponent *e, icalproperty_kind kind)
{
    for (icalproperty *p; (p = icalcomponent_get_first_property(e, kind));) {
        icalcomponent_remove_property(e, p);
        icalproperty_free(p);
    }
}
// The same kind of time as another one, so that both mean the same zone.
static icalproperty *time_like(icalproperty_kind kind, int64_t when, struct icaltimetype like)
{
    struct icaltimetype t;
    const icaltimezone *utc = icaltimezone_get_utc_timezone();
    char text[40];
    if (like.is_date) t = icaltime_from_timet_with_zone((time_t)when, 1, NULL);
    else if (floating(like)) {
        struct tm own_time;
        time_t at = (time_t)when;
        localtime_r(&at, &own_time);
        t = icaltime_from_timet_with_zone(timegm(&own_time), 0, NULL);
    } else {
        t = icaltime_from_timet_with_zone((time_t)when, 0, (icaltimezone *)utc);
        if (like.zone != utc) t = icaltime_convert_to_zone(t, (icaltimezone *)like.zone);
    }
    if (t.is_date) snprintf(text, sizeof text, "%04d%02d%02d", t.year, t.month, t.day);
    else snprintf(text, sizeof text, "%04d%02d%02dT%02d%02d%02d%s", t.year, t.month, t.day, t.hour, t.minute, t.second, like.zone == utc ? "Z" : "");
    icalproperty *p = icalproperty_new(kind);
    icalproperty_set_value_from_string(p, text, like.is_date ? "DATE" : "DATE-TIME");
    if (like.is_date) icalproperty_set_parameter(p, icalparameter_new_value(ICAL_VALUE_DATE));
    else if (like.zone && like.zone != utc) icalproperty_set_parameter(p, icalparameter_new_tzid(icaltimezone_get_tzid((icaltimezone *)like.zone)));
    return p;
}

bool ics_without(struct text *out, const char *source, int64_t which, int64_t now)
{
    icalcomponent *c = read_source(source);
    icalcomponent *whole = NULL, *own_entry = NULL;
    if (c) for EVENTS(c, e) {
        struct icaltimetype meant = time_in(e, ICAL_RECURRENCEID_PROPERTY);
        if (icaltime_is_null_time(meant)) whole = e;
        else if (seconds(meant) == which) own_entry = e;
    }
    if (own_entry) {
        icalcomponent_remove_component(c, own_entry);
        icalcomponent_free(own_entry);
    }
    if (whole) {
        icalcomponent_add_property(whole, time_like(ICAL_EXDATE_PROPERTY, which, icalcomponent_get_dtstart(whole)));
        stamp(whole, now);
    }
    bool good = (whole || own_entry) && write_out(out, c);
    if (c) icalcomponent_free(c);
    return good;
}

static void set_reminder(icalcomponent *e, int remind)
{
    for (icalcomponent *a = icalcomponent_get_first_component(e, ICAL_VALARM_COMPONENT); a; a = icalcomponent_get_first_component(e, ICAL_VALARM_COMPONENT)) {
        icalcomponent_remove_component(e, a);
        icalcomponent_free(a);
    }
    if (remind == ICS_NO_REMINDER) return;
    char alarm[120];
    snprintf(alarm, sizeof alarm, "BEGIN:VALARM\r\nACTION:DISPLAY\r\nDESCRIPTION:Reminder\r\nTRIGGER:%sPT%dM\r\nEND:VALARM\r\n", remind > 0 ? "-" : "", abs(remind));
    icalcomponent *a = icalparser_parse_string(alarm);
    if (a) icalcomponent_add_component(e, a);
}

static const char *const rules[] = { NULL, "FREQ=DAILY", "FREQ=WEEKLY", "FREQ=WEEKLY;INTERVAL=2", "FREQ=MONTHLY", "FREQ=YEARLY" };
static const char *rule_of(int repeat) { return repeat > 0 && repeat < (int)(sizeof rules / sizeof *rules) ? rules[repeat] : NULL; }

bool ics_change(struct text *out, const char *source, const struct ics_event *to, int repeat, int64_t now)
{
    icalcomponent *c = read_source(source), *e = c ? icalcomponent_get_first_component(c, ICAL_VEVENT_COMPONENT) : NULL;
    bool good = e && !repeats(e) && !icalcomponent_get_next_component(c, ICAL_VEVENT_COMPONENT);
    struct ics_event old = {0};
    if (good && span(e, &old)) {
        describe(e, &old);
        struct icaltimetype like = icalcomponent_get_dtstart(e);
        // From a whole day to a time there's no zone to go by.
        if (to->all_day != (bool)like.is_date) like = (struct icaltimetype){ .is_date = to->all_day, .zone = to->all_day ? NULL : icaltimezone_get_utc_timezone() };
        if (to->start != old.start || to->end != old.end || to->all_day != old.all_day) {
            icalproperty *start = time_like(ICAL_DTSTART_PROPERTY, to->start, like), *end = time_like(ICAL_DTEND_PROPERTY, to->end, like);
            drop(e, ICAL_DTSTART_PROPERTY);
            drop(e, ICAL_DTEND_PROPERTY);
            drop(e, ICAL_DURATION_PROPERTY);
            icalcomponent_add_property(e, start);
            icalcomponent_add_property(e, end);
        }
        // What was cut for the screen stays whole there unless it was changed.
        if (strcmp(to->title, old.title)) icalcomponent_set_summary(e, to->title);
        if (strcmp(to->place, old.place)) icalcomponent_set_location(e, to->place);
        if (to->remind != old.remind) set_reminder(e, to->remind);
        if (rule_of(repeat)) {
            icalproperty *p = icalproperty_new(ICAL_RRULE_PROPERTY);
            icalproperty_set_value_from_string(p, rule_of(repeat), "RECUR");
            icalcomponent_add_property(e, p);
        }
        icalcomponent_set_sequence(e, icalcomponent_get_sequence(e) + 1);
        stamp(e, now);
        good = write_out(out, c);
    } else good = false;
    if (c) icalcomponent_free(c);
    return good;
}

// --- new ones ---

// Hours, minutes and seconds as the rule of a time zone has them, in seconds.
static const char *amount(const char *s, int *out)
{
    int sign = *s == '-' ? -1 : 1, parts[3] = {0};
    if (*s == '-' || *s == '+') ++s;
    for (int i = 0; i < 3; ++i) {
        while (*s >= '0' && *s <= '9' && parts[i] < 1000) parts[i] = parts[i]*10 + *s++ - '0';
        if (*s != ':') break;
        ++s;
    }
    *out = sign * (parts[0]*3600 + parts[1]*60 + parts[2]);
    return s;
}
static const char *skip_name(const char *s) { return *s == '<' ? s + strcspn(s, ">") + (strchr(s, '>') != NULL) : s + strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"); }

static void change_rule(struct text *out, const char *rule, const char *what, int from, int to)
{
    static const char days[][3] = { "SU", "MO", "TU", "WE", "TH", "FR", "SA" };
    int month = 0, week = 0, day = 0, at = 7200;
    if (sscanf(rule, ",M%d.%d.%d", &month, &week, &day) != 3 || month < 1 || month > 12 || week < 1 || week > 5 || day < 0 || day > 6) return;
    const char *slash = rule + 1 + strcspn(rule + 1, "/,");
    if (*slash == '/') amount(slash + 1, &at);
    if (at == 86400) --at; // Midnight at the end of the last Thursday could be in the next month.
    // Later than that is on the day after, which iCalendar says in days of the month.
    int late = at / 86400;
    at -= late * 86400;
    struct tm t = { .tm_year = 70, .tm_mon = month - 1, .tm_mday = 1 };
    timegm(&t); // Works out the weekday
    int first = week == 5 ? 25 : (week - 1)*7 + 1; // Of the seven days that it can be. February has no fifth week.
    t.tm_mday = first + (day - t.tm_wday + 7 - (first - 1) % 7) % 7 + late;
    timegm(&t);
    text_format(out, "BEGIN:%s\r\nDTSTART:1970%02d%02dT%02d%02d%02d\r\nTZOFFSETFROM:%c%02d%02d\r\nTZOFFSETTO:%c%02d%02d\r\n", what, t.tm_mon + 1, t.tm_mday,
                at / 3600, at / 60 % 60, at % 60, from < 0 ? '-' : '+', abs(from) / 3600, abs(from) / 60 % 60, to < 0 ? '-' : '+', abs(to) / 3600, abs(to) / 60 % 60);
    if (!late) text_format(out, "RRULE:FREQ=YEARLY;BYMONTH=%d;BYDAY=%d%s\r\n", month, week == 5 ? -1 : week, days[day]);
    else {
        text_format(out, "RRULE:FREQ=YEARLY;BYMONTH=%d;BYDAY=%s;BYMONTHDAY=", month, days[(day + late) % 7]);
        for (int i = 0; i < 7 && first + late + i <= 31; ++i) text_format(out, i ? ",%d" : "%d", first + late + i);
        text_put(out, "\r\n");
    }
    text_format(out, "END:%s\r\n", what);
}
static void write_zone(struct text *out, const struct ics_zone *zone)
{
    int standard = 0, summer;
    const char *s = amount(skip_name(zone->rule), &standard);
    standard = -standard;
    summer = standard + 3600;
    text_format(out, "BEGIN:VTIMEZONE\r\nTZID:%s\r\n", zone->name);
    const char *rest = *s && *s != ',' ? skip_name(s) : s;
    if (*rest && *rest != ',') {
        rest = amount(rest, &summer);
        summer = -summer;
    }
    const char *second = *rest == ',' ? strchr(rest + 1, ',') : NULL;
    if (second) {
        change_rule(out, rest, "DAYLIGHT", standard, summer);
        change_rule(out, second, "STANDARD", summer, standard);
    } else {
        text_format(out, "BEGIN:STANDARD\r\nDTSTART:19700101T000000\r\nTZOFFSETFROM:%c%02d%02d\r\nTZOFFSETTO:%c%02d%02d\r\nEND:STANDARD\r\n",
                    standard < 0 ? '-' : '+', abs(standard) / 3600, abs(standard) / 60 % 60, standard < 0 ? '-' : '+', abs(standard) / 3600, abs(standard) / 60 % 60);
    }
    text_put(out, "END:VTIMEZONE\r\n");
}

bool ics_make(struct text *out, const struct ics_event *event, int repeat, const char *uid, const struct ics_zone *zone, int64_t now)
{
    struct text frame = {0};
    bool zoned = !event->all_day && *zone->name && *zone->rule;
    text_put(&frame, "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//OpenFlip//Mail//EN\r\n");
    if (zoned) write_zone(&frame, zone);
    text_format(&frame, "BEGIN:VEVENT\r\nUID:%s\r\n", uid);
    if (rule_of(repeat)) text_format(&frame, "RRULE:%s\r\n", rule_of(repeat));
    text_put(&frame, "END:VEVENT\r\nEND:VCALENDAR\r\n");
    icalcomponent *c = frame.bad ? NULL : read_source(frame.data), *e = c ? icalcomponent_get_first_component(c, ICAL_VEVENT_COMPONENT) : NULL;
    if (e) {
        struct icaltimetype like = { .is_date = event->all_day };
        if (zoned) like.zone = icalcomponent_get_timezone(c, zone->name);
        if (!like.zone && !event->all_day) like.zone = icaltimezone_get_utc_timezone();
        icalcomponent_add_property(e, time_like(ICAL_DTSTART_PROPERTY, event->start, like));
        icalcomponent_add_property(e, time_like(ICAL_DTEND_PROPERTY, event->end, like));
        icalcomponent_set_summary(e, event->title);
        if (*event->place) icalcomponent_set_location(e, event->place);
        set_reminder(e, event->remind);
        stamp(e, now);
    }
    bool good = e && write_out(out, c);
    if (c) icalcomponent_free(c);
    text_free(&frame);
    return good;
}
