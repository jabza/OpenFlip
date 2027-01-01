#define _POSIX_C_SOURCE 200809L
#include "when.h"
#include "settings.h"
#include <stdio.h>
#include <time.h>

static struct tm local(int64_t ms)
{
    struct tm t = {0};
    localtime_r(&(time_t){(time_t)(ms / 1000)}, &t);
    return t;
}

// The day number in the calendar, which a summer time change doesn't shift.
static int day(const struct tm *t)
{
    int y = t->tm_year + 1900 - (t->tm_mon < 2), m = (t->tm_mon + 10) % 12, era = y / 400, of = y % 400;
    return era*146097 + of*365 + of/4 - of/100 + (153*m + 2)/5 + t->tm_mday - 1;
}

int when_days(int64_t from, int64_t to)
{
    struct tm a = local(from), b = local(to);
    return day(&b) - day(&a);
}

void when_time(char *out, int size, int64_t when)
{
    struct tm t = local(when);
    if (when <= 0) *out = 0;
    else if (setting(SET_clock_12h)) snprintf(out, size, "%d:%02d%s", (t.tm_hour + 11) % 12 + 1, t.tm_min, t.tm_hour < 12 ? "am" : "pm");
    else snprintf(out, size, "%02d:%02d", t.tm_hour, t.tm_min);
}

static void date(char *out, int size, int64_t when, int64_t today, const char *near)
{
    struct tm t = local(when), now = local(today);
    strftime(out, (size_t)size, t.tm_year == now.tm_year ? near : "%d %b %Y", &t);
}

void when_short(char *out, int size, int64_t when, int64_t today)
{
    *out = 0;
    if (when <= 0 || today <= 0) return;
    int ago = when_days(when, today);
    struct tm t = local(when);
    if (!ago) when_time(out, size, when);
    else if (ago == 1) snprintf(out, size, "Yesterday");
    else if (ago > 1 && ago < 7) strftime(out, (size_t)size, "%a", &t);
    else date(out, size, when, today, "%d %b");
}

void when_day(char *out, int size, int64_t when, int64_t today)
{
    *out = 0;
    if (when <= 0) return;
    int ago = when_days(when, today);
    if (today > 0 && (!ago || ago == 1 || ago == -1)) snprintf(out, size, "%s", !ago ? "Today" : ago > 0 ? "Yesterday" : "Tomorrow");
    else date(out, size, when, today, "%a %d %b");
}

void when_length(char *out, int size, int seconds)
{
    if (seconds < 3600) snprintf(out, size, "%d:%02d", seconds / 60, seconds % 60);
    else snprintf(out, size, "%d:%02d:%02d", seconds / 3600, seconds / 60 % 60, seconds % 60);
}
