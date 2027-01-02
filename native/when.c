#define _POSIX_C_SOURCE 200809L
#include "when.h"
#include "lang.h"
#include "settings.h"
#include <stdio.h>
#include <time.h>

static struct tm local(int64_t ms)
{
    struct tm t = {0};
    localtime_r(&(time_t){(time_t)(ms / 1000)}, &t);
    return t;
}

const char *when_weekday(int day)
{
    static const char *const names[] = { N_("Sun"), N_("Mon"), N_("Tue"), N_("Wed"), N_("Thu"), N_("Fri"), N_("Sat") };
    return T(names[day]);
}

const char *when_month(int month)
{
    static const char *const names[] = {
        N_("Jan"), N_("Feb"), N_("Mar"), N_("Apr"), N_("May"), N_("Jun"), N_("Jul"), N_("Aug"), N_("Sep"), N_("Oct"), N_("Nov"), N_("Dec")
    };
    return T(names[month]);
}

void when_date_text(char *out, int size, enum when_date form, const struct tm *t)
{
    const char *month = when_month(t->tm_mon);
    int year = t->tm_year + 1900;
    if (form == WHEN_DAY) snprintf(out, size, T("%s %02d %s|Fri 01 Jan"), when_weekday(t->tm_wday), t->tm_mday, month);
    else if (form == WHEN_SHORT) snprintf(out, size, T("%02d %s|01 Jan"), t->tm_mday, month);
    else if (form == WHEN_YEAR) snprintf(out, size, T("%02d %s %d|01 Jan 2027"), t->tm_mday, month, year);
    else snprintf(out, size, "%s %d", month, year);
}

int when_number(const struct tm *date)
{
    // Years begin in March here, so that a leap day is the last day of one.
    int months = (date->tm_year + 1900)*12 + date->tm_mon - 2, y = months / 12, m = months % 12;
    return y*365 + y/4 - y/100 + y/400 + (153*m + 2)/5 + date->tm_mday - 1;
}

struct tm when_date(int number)
{
    int of = number % 146097, y = (of - of/1460 + of/36524 - of/146096) / 365;
    int day = of - (y*365 + y/4 - y/100), m = (5*day + 2) / 153;
    return (struct tm){ .tm_year = number/146097*400 + y + (m > 9) - 1900, .tm_mon = (m + 2) % 12,
                        .tm_mday = day - (153*m + 2)/5 + 1, .tm_wday = (number + 3) % 7 };
}

int when_today(int64_t wall)
{
    struct tm t = local(wall);
    return when_number(&t);
}

int64_t when_moment(int number, int minute)
{
    struct tm t = when_date(number);
    t.tm_hour = minute / 60;
    t.tm_min = minute % 60;
    t.tm_isdst = -1;
    return (int64_t)mktime(&t) * 1000;
}

int when_days(int64_t from, int64_t to) { return when_today(to) - when_today(from); }

void when_clock(char *out, int size, int hour, int minute)
{
    if (setting(SET_clock_12h)) snprintf(out, size, "%d:%02d%s", (hour + 11) % 12 + 1, minute, hour < 12 ? "am" : "pm");
    else snprintf(out, size, "%02d:%02d", hour, minute);
}

void when_time(char *out, int size, int64_t when)
{
    struct tm t = local(when);
    if (when <= 0) *out = 0;
    else when_clock(out, size, t.tm_hour, t.tm_min);
}

static void date(char *out, int size, int64_t when, int64_t today, enum when_date near)
{
    struct tm t = local(when), now = local(today);
    when_date_text(out, size, t.tm_year == now.tm_year ? near : WHEN_YEAR, &t);
}

void when_short(char *out, int size, int64_t when, int64_t today)
{
    *out = 0;
    if (when <= 0 || today <= 0) return;
    int ago = when_days(when, today);
    struct tm t = local(when);
    if (!ago) when_time(out, size, when);
    else if (ago > 0 && ago < 7) snprintf(out, size, "%s", when_weekday(t.tm_wday));
    else date(out, size, when, today, WHEN_SHORT);
}

void when_day(char *out, int size, int64_t when, int64_t today)
{
    *out = 0;
    if (when <= 0) return;
    int ago = when_days(when, today);
    if (today > 0 && (!ago || ago == 1 || ago == -1)) snprintf(out, size, "%s", !ago ? T("Today") : ago > 0 ? T("Yesterday") : T("Tomorrow"));
    else date(out, size, when, today, WHEN_DAY);
}

void when_length(char *out, int size, int seconds)
{
    if (seconds < 3600) snprintf(out, size, "%d:%02d", seconds / 60, seconds % 60);
    else snprintf(out, size, "%d:%02d:%02d", seconds / 3600, seconds / 60 % 60, seconds % 60);
}
