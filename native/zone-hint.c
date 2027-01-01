#define _POSIX_C_SOURCE 200809L
#include "zone-hint.h"
#include "home.h"
#include "phone/phone.h"
#include <ctype.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>

// Mobile country codes (ITU E.212) and the cities from zones.h in that country, the
// largest first. Places with a few thousand people and a time of their own are left
// out, such as those on Mexico's border.
static const struct { short from, to, city; } cities[] = {
    {202, 202, 21}, {204, 204, 4}, {206, 206, 5}, {208, 208, 3},        // Greece, Netherlands, Belgium, France
    {214, 214, 7}, {214, 214, 30}, {216, 216, 13}, {220, 220, 24},      // Spain and the Canaries, Hungary, Serbia
    {222, 222, 8}, {226, 226, 22}, {228, 228, 10}, {230, 230, 11},      // Italy, Romania, Switzerland, Czechia
    {232, 232, 9}, {234, 235, 0}, {238, 238, 14}, {240, 240, 16},       // Austria, United Kingdom, Denmark, Sweden
    {242, 242, 15}, {244, 244, 17}, {246, 246, 20}, {247, 247, 19},     // Norway, Finland, Lithuania, Latvia
    {248, 248, 18}, {250, 250, 27}, {255, 255, 25}, {260, 260, 12},     // Estonia, Russia, Ukraine, Poland
    {262, 262, 6}, {268, 268, 2}, {268, 268, 29}, {272, 272, 1},        // Germany, Portugal and the Azores, Ireland
    {274, 274, 28}, {284, 284, 23}, {286, 286, 26},                     // Iceland, Bulgaria, Turkey
    {302, 302, 81}, {302, 302, 74}, {302, 302, 79}, {302, 302, 82}, {302, 302, 83}, // Canada
    {310, 316, 80}, {310, 316, 73}, {310, 316, 77}, {310, 316, 75}, {310, 316, 76}, // United States
    {310, 316, 71}, {310, 316, 72},
    {334, 334, 78}, {404, 406, 46}, {410, 410, 45}, {412, 412, 43},     // Mexico, India, Pakistan, Afghanistan
    {413, 413, 47}, {414, 414, 50}, {415, 415, 39}, {420, 420, 40},     // Sri Lanka, Myanmar, Lebanon, Saudi Arabia
    {424, 424, 42}, {425, 425, 38}, {429, 429, 48}, {430, 431, 42},     // Emirates, Israel, Nepal
    {432, 432, 41}, {434, 434, 44}, {440, 441, 61}, {450, 450, 60},     // Iran, Uzbekistan, Japan, South Korea
    {452, 452, 52}, {454, 454, 57}, {460, 461, 58}, {466, 466, 59},     // Vietnam, Hong Kong, China, Taiwan
    {470, 470, 49}, {502, 502, 55},                                     // Bangladesh, Malaysia
    {505, 505, 66}, {505, 505, 67}, {505, 505, 65}, {505, 505, 62}, {505, 505, 64}, {505, 505, 68}, {505, 505, 63}, // Australia
    {510, 510, 53}, {515, 515, 56}, {520, 520, 51}, {525, 525, 54},     // Indonesia, Philippines, Thailand, Singapore
    {530, 530, 69}, {542, 542, 70}, {602, 602, 34}, {604, 604, 31},     // New Zealand, Fiji, Egypt, Morocco
    {620, 620, 33}, {621, 621, 32}, {636, 636, 36}, {639, 639, 35},     // Ghana, Nigeria, Ethiopia, Kenya
    {655, 655, 37}, {716, 716, 85}, {722, 722, 89}, {724, 724, 91},     // South Africa, Peru, Argentina, Brazil
    {730, 730, 88}, {732, 732, 84}, {734, 734, 86}, {736, 736, 87},     // Chile, Colombia, Venezuela, Bolivia
    {748, 748, 90},                                                     // Uruguay
};

// --- The POSIX rule. wasi-libc can't read one, and TZ belongs to the clock. ---

static const char *skip_name(const char *c)
{
    if (*c == '<') return strchr(c, '>') + 1;
    while (isalpha((unsigned char)*c)) ++c;
    return c;
}

static int read_number(const char **c)
{
    int n = 0;
    while (isdigit((unsigned char)**c)) n = 10*n + *(*c)++ - '0';
    return n;
}

static int read_minutes(const char **c) // "-5:30"
{
    bool minus = **c == '-';
    if (**c == '-' || **c == '+') ++*c;
    int minutes = 60 * read_number(c);
    if (**c == ':') ++*c, minutes += read_number(c);
    return minus ? -minutes : minutes;
}

static int64_t days(int year, int month) // From 1970 to the first of a month
{
    static const short before[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    int y = year - (month <= 2), leap = y/4 - y/100 + y/400 - 477;
    return 365*(int64_t)(year - 1970) + leap + before[month - 1];
}

static int64_t read_change(const char **c, int year) // ",M3.5.0/1" in local minutes since 1970
{
    *c += 2;
    int month = read_number(c);
    ++*c;
    int week = read_number(c);
    ++*c;
    int weekday = read_number(c), at = 120;
    if (**c == '/') ++*c, at = read_minutes(c);
    int64_t first = days(year, month), end = month == 12 ? days(year + 1, 1) : days(year, month + 1);
    int64_t day = first + (weekday - (first + 4) % 7 + 7) % 7 + 7*(week - 1); // 1970 began on a Thursday
    return (day < end ? day : day - 7) * 1440 + at; // The fifth is the last.
}

int zone_offset(const char *rule, int64_t wall_ms)
{
    rule = skip_name(rule);
    int usual = -read_minutes(&rule), summer = usual + 60; // POSIX counts to the west
    if (!*rule) return usual;
    rule = skip_name(rule);
    if (*rule != ',') summer = -read_minutes(&rule);
    int64_t minute = wall_ms / 60000;
    time_t local = (time_t)((minute + usual) * 60);
    struct tm t;
    gmtime_r(&local, &t);
    int64_t begin = read_change(&rule, t.tm_year + 1900) - usual;
    int64_t end = read_change(&rule, t.tm_year + 1900) - summer;
    bool is_summer = begin < end ? minute >= begin && minute < end : minute >= begin || minute < end;
    return is_summer ? summer : usual;
}

// --- The guess ---

int zone_hint(int country, int offset, int64_t wall_ms)
{
    int found = -1;
    for (size_t i = 0; i < sizeof cities / sizeof *cities; ++i) {
        if (country < cities[i].from || country > cities[i].to) continue;
        const char *rule = home_zone_rule(cities[i].city);
        if (zone_offset(rule, wall_ms) != offset) continue;
        // Two that only agree at this time of the year. One of them would be wrong later.
        if (found >= 0 && strcmp(rule, home_zone_rule(found))) return -1;
        if (found < 0) found = cities[i].city;
    }
    return found;
}

int phone_zone_hint(void)
{
    struct phone_status s;
    struct phone_time t;
    phone_status(&s);
    return phone_time(&t) ? zone_hint(s.country, t.offset, t.wall - t.age) : -1;
}
