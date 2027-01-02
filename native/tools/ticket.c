#include "ticket.h"
#include "text.h"
#include "when.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

// The order of the lines in a file says little, so this goes by their places.
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
enum { LINES = 160, FAR = 99999 };            // A page is 1000 wide
struct line { int x, y, h; char text[96]; };
static struct line line[LINES];
static int lines;

static void read_lines(const char *s)
{
    for (lines = 0; *s && lines < LINES; s += strcspn(s, "\n"), s += *s == '\n') {
        struct line *l = &line[lines];
        long place[3];
        bool fine = true;
        // The numbers come from the program that reads files, so they may be anything.
        for (int i = 0; i < 3 && fine; ++i) {
            char *end;
            place[i] = strtol(s, &end, 10);
            fine = end > s && *end == '\t' && place[i] > (i < 2 ? -FAR : 0) && place[i] < FAR;
            s = end + fine;
        }
        if (!fine) continue;
        l->x = (int)place[0], l->y = (int)place[1], l->h = (int)place[2];
        size_t n = strcspn(s, "\n") + 1;
        text_copy(l->text, n < sizeof l->text ? n : sizeof l->text, s);
        if (*l->text) ++lines;
    }
}

static bool beside(const struct line *a, const struct line *b) { return abs(a->y - b->y) < (a->h < b->h ? a->h : b->h) / 2 + 1; }

static int by_place(const void *a, const void *b)
{
    const struct line *l = a, *m = b;
    return l->y != m->y ? l->y - m->y : l->x - m->x;
}

// From the top, and from the left where they stand beside each other
static void in_order(void)
{
    qsort(line, (size_t)lines, sizeof *line, by_place);
    for (int i = 1, row = 0; i < lines; ++i) {
        if (beside(&line[row], &line[i])) line[i].y = line[row].y;
        else row = i;
    }
    qsort(line, (size_t)lines, sizeof *line, by_place);
}

static bool upper(char c) { return c >= 'A' && c <= 'Z'; }
static bool digit(char c) { return c >= '0' && c <= '9'; }

// "YRK - LDS", and nothing that only looks like it
static bool stations_in(const char *s, struct ticket *t)
{
    for (; *s; ++s) {
        if (!(upper(s[0]) && upper(s[1]) && upper(s[2]))) continue;
        const char *dash = s + 3 + (s[3] == ' ');
        int wide = *dash == '-' ? 1 : !strncmp(dash, "\u2013", 3) || !strncmp(dash, "\u2192", 3) ? 3 : 0;
        const char *to = dash + wide + (dash[wide] == ' ');
        if (!wide || !(upper(to[0]) && upper(to[1]) && upper(to[2])) || upper(to[3])) continue;
        snprintf(t->from, sizeof t->from, "%.3s", s);
        snprintf(t->to, sizeof t->to, "%.3s", to);
        if (station_name(t->from) && station_name(t->to)) return true;
    }
    return false;
}

// "12 Jan 2027" or "12-Jan-2027"
static int day_in(const char *s)
{
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    for (; *s; ++s) {
        int day, year, n = 0;
        char month[4];
        if (!digit(*s) || sscanf(s, "%2d%*1[ -]%3[A-Za-z]%*1[ -]%4d%n", &day, month, &year, &n) < 3 || !n || year < 2020 || day < 1 || day > 31) continue;
        for (int i = 0; i < 12; ++i)
            if (!strncasecmp(months + 3*i, month, 3)) return when_number(&(struct tm){ .tm_year = year - 1900, .tm_mon = i, .tm_mday = day });
    }
    return 0;
}

// "09:08", alone or before something else
static int time_in(const char *s)
{
    if (!digit(s[0]) || !digit(s[1]) || s[2] != ':' || !digit(s[3]) || !digit(s[4]) || digit(s[5])) return -1;
    int minute = (s[0] - '0') * 600 + (s[1] - '0') * 60 + (s[3] - '0') * 10 + s[4] - '0';
    return minute < 24*60 ? minute : -1;
}

// What stands under a word, or after it on the same line
static void under(const char *label, char *out, size_t size)
{
    size_t n = strlen(label);
    for (int i = 0; i < lines; ++i) {
        const char *rest = line[i].text + n;
        if (strncasecmp(line[i].text, label, n) || (*rest && *rest != ':' && *rest != ' ')) continue;
        rest += strspn(rest, ": ");
        if (*rest) {
            text_copy(out, size, rest);
            return;
        }
        const struct line *best = NULL;
        for (int k = 0; k < lines; ++k) {
            const struct line *l = &line[k];
            if (l->y <= line[i].y + line[i].h / 2 || l->y > line[i].y + 5 * line[i].h || abs(l->x - line[i].x) > 60) continue;
            if (!best || l->y < best->y) best = l;
        }
        if (best) text_copy(out, size, best->text);
        return;
    }
}

// Eleven letters and digits under the code, which an office asks for
static bool is_number(const char *s)
{
    size_t n = strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789");
    return n >= 9 && n <= 13 && !s[n] && strpbrk(s, "0123456789") && strpbrk(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZ");
}

static const char *seat_in(const char *s)
{
    const char *at = strstr(s, "Coach ");
    return at && (at == s || at[-1] == ' ') ? at : NULL;
}

// "ADULT" as a word among others
static void calm(char *s)
{
    for (const char *c = s; *c; ++c) if (*c >= 'a' && *c <= 'z') return;
    for (bool first = true; *s; first = !upper(*s) && !(*s >= 'a' && *s <= 'z'), ++s) if (upper(*s) && !first) *s = (char)(*s + 32);
}

// Below "Itinerary": a station, when it leaves, the train, when it arrives, and a station that the next train may leave from
static void read_trains(struct ticket *t)
{
    int i = 0;
    const char *last = "";
    bool riding = false;
    while (i < lines && strncasecmp(line[i].text, "Itinerary", 9)) ++i;
    for (++i; i < lines; ++i) {
        const char *s = line[i].text + strspn(line[i].text, "\u2022 ");
        int minute = time_in(s);
        struct ticket_train *now = &t->train[t->trains];
        if (minute < 0) {
            const char *seat = seat_in(s);
            size_t n = riding ? strlen(now->name) : 0;
            if (!riding) last = s;
            else if (seat && !*now->seat) COPY(now->seat, seat);
            if (riding && seat != s && n + 3 < sizeof now->name) {
                snprintf(now->name + n, sizeof now->name - n, "%s%.*s", n ? ", " : "", (int)(seat ? seat - s : (long)strlen(s)), s);
                for (n = strlen(now->name); n && strchr(" ,", now->name[n - 1]);) now->name[--n] = 0;
            }
            continue;
        }
        // The station may be above the time, or beside it.
        const char *place = s[5] ? s + 5 + strspn(s + 5, " ") : i + 1 < lines && beside(&line[i], &line[i + 1]) ? line[i + 1].text : NULL;
        if (!riding) {
            if (t->trains == COUNT(t->train)) return;
            *now = (struct ticket_train){ .leave = minute, .arrive = -1 };
            COPY(now->from, place ? place : last);
        } else {
            now->arrive = minute;
            if (!place && i + 1 < lines) place = line[i + 1].text;
            COPY(now->to, place ? place : "");
            last = now->to;
            ++t->trains;
        }
        riding = !riding;
        if (place && i + 1 < lines && place >= line[i + 1].text && place < line[i + 1].text + sizeof line->text) ++i;
    }
}

bool ticket_read(struct ticket *t, const char *from)
{
    static const char *const kinds[] = { "Advance", "Anytime", "Off-Peak", "Super Off-Peak", "Evening", "Weekend", "Season", "Day ", "First " };
    memset(t, 0, sizeof *t);
    read_lines(from);
    in_order();
    int at = 0;
    while (at < lines && !stations_in(line[at].text, t)) ++at;
    if (at == lines) {
        memset(t, 0, sizeof *t);
        return false;
    }
    // The date is on the same line, and another one further down may be when it was bought.
    for (int i = 0; i < lines && !t->day; ++i) if (beside(&line[i], &line[at])) t->day = day_in(line[i].text);
    for (int i = 0; i < lines && !t->day; ++i) t->day = day_in(line[i].text);
    under("Ticket type", t->kind, sizeof t->kind);
    for (int i = 0; i < lines && !*t->kind; ++i)
        for (int k = 0; k < COUNT(kinds); ++k) if (!strncasecmp(line[i].text, kinds[k], strlen(kinds[k]))) COPY(t->kind, line[i].text);
    under("Route", t->route, sizeof t->route);
    for (int i = 0; i < lines; ++i) {
        const char *s = line[i].text;
        if (!*t->who && (!strncasecmp(s, "Adult", 5) || !strncasecmp(s, "Child", 5) || !strncasecmp(s, "1 x ", 4))) COPY(t->who, s);
        if (!*t->number && is_number(s)) COPY(t->number, s);
    }
    calm(t->kind);
    calm(t->who);
    read_trains(t);
    char coach[8] = "", seat[8] = "", leave[8] = "";
    under("Depart", leave, sizeof leave);
    under("Coach", coach, sizeof coach);
    under("Seat", seat, sizeof seat);
    t->leave = t->trains ? t->train[0].leave : time_in(leave);
    if (t->trains && *t->train[0].seat) COPY(t->seat, t->train[0].seat);
    else if (*coach && *seat) snprintf(t->seat, sizeof t->seat, "Coach %s Seat %s", coach, seat);
    return true;
}
