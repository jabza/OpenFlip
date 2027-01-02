#define _GNU_SOURCE
#include "trains.h"
#include "app.h"
#include "lang.h"
#include "os.h"
#include "phone/phone.h"
#include "platform.h"
#include "stations-gb.h"
#include "text.h"
#include "ui.h"
#include "when.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

enum { CODE = STATION_CODE - 1, FOUND = 40, FIELD_H = 38, DAY_MIN = 24*60, STEP = 15, MORNING = 9*60, NOW = -1, NOTE_MS = 3000 };
enum row { FROM, TO, DAY, TIME, BACK, BACK_TIME, WHO, FIND };

static enum { FORM, PICK, TRAVELLERS } page;
static void (*then)(const struct journey *j);
static const char *from, *to;             // entries of the list, or NULL
static int day, minute, back, back_minute; // minute may be NOW. back is 0 without a way back
static struct ui_list form;
static char typed[5];
static const char *note;
static int64_t note_until;

// --- the stations ---

static const char *name(const char *station) { return station + CODE; }
static const char *after(const char *station) { return station + strlen(station) + 1; }

static void code(const char *station, char out[STATION_CODE])
{
    snprintf(out, STATION_CODE, "%.*s", (int)strcspn(station, " ") < CODE ? (int)strcspn(station, " ") : CODE, station);
}

static const char *station(const char *wanted)
{
    char one[STATION_CODE];
    const char *s = stations;
    for (int i = 0; i < STATIONS; ++i, s = after(s)) {
        code(s, one);
        if (!strcmp(one, wanted)) return s;
    }
    return NULL;
}

const char *station_name(const char *wanted)
{
    const char *s = station(wanted);
    return s ? name(s) : NULL;
}

static bool letter(char c) { return isalnum((unsigned char)c); }

// The same letters in the same order
static bool alike(const char *a, const char *b)
{
    for (;; ++a, ++b) {
        while (*a && !letter(*a)) ++a;
        while (*b && !letter(*b)) ++b;
        if (!*a || tolower((unsigned char)*a) != tolower((unsigned char)*b)) return !*a && !*b;
    }
}

bool station_code(const char *wanted, char out[STATION_CODE])
{
    const char *s = stations;
    for (int i = 0; i < STATIONS; ++i, s = after(s)) {
        if (s[CODE - 1] != ' ' || !alike(name(s), wanted)) continue;
        code(s, out);
        return true;
    }
    return false;
}

// --- who travels ---

// The railcards that go for the whole country, as the ticket site's addresses have them. These are names.
static const struct { char code[4]; const char *name; } cards[] = {
    { "", N_("None|railcard") }, { "TSU", "16-17 Saver" }, { "YNG", "16-25" }, { "TST", "26-30" }, { "DIC", "Disabled Child" },
    { "DIS", "Disabled" }, { "FAM", "Family" }, { "HMF", "HM Forces" }, { "NEW", "Network" }, { "SRN", "Senior" },
    { "2TR", "Two Together" }, { "VET", "Veterans" }
};
static struct travellers who;
static struct ui_list party;

static int card(void)
{
    for (int i = 0; i < COUNT(cards); ++i) if (!strcmp(cards[i].code, who.card)) return i;
    return 0;
}

static void who_load(void)
{
    static bool loaded;
    if (loaded) return;
    loaded = true;
    bool good = store_load("travellers", &who, sizeof who) == sizeof who && who.adults + who.children > 0 && who.adults + who.children <= PEOPLE;
    who.card[sizeof who.card - 1] = 0;
    if (!good) who = (struct travellers){ .adults = 1 };
    if (!card()) *who.card = 0;
    if (!who.cards || who.cards > who.adults + who.children) who.cards = 1;
}

static void party_row(int i, struct ui_row *out, void *ctx)
{
    static char text[4][40];
    static const char *const names[] = { N_("Adults"), N_("Children, 5 to 15"), N_("Railcard"), N_("Railcards") };
    char plain[32];
    (void)ctx;
    if (i == 2) COPY(plain, card() ? cards[card()].name : T(cards->name));
    else snprintf(plain, sizeof plain, "%d", i == 0 ? who.adults : i == 1 ? who.children : who.cards);
    snprintf(text[i], sizeof text[i], i == party.selected ? "< %s >" : "%s", plain);
    out->text = T(names[i]);
    out->tag = text[i];
}

static int people(void) { return who.adults + who.children; }

static void party_settle(void)
{
    if (who.cards > people()) who.cards = (uint8_t)people();
    party.count = card() && people() > 1 ? 4 : 3;
}

static enum app_action party_key(enum handset_key k)
{
    int way = k == HS_LEFT ? -1 : 1;
    bool sides = k == HS_LEFT || k == HS_RIGHT || k == HS_OK;
    if (k == HS_BACK || k == HS_LEFT_SOFT) {
        store_save("travellers", &who, sizeof who);
        page = FORM;
    } else if (party.selected == 2 && sides) strcpy(who.card, cards[(card() + COUNT(cards) + way) % COUNT(cards)].code);
    else if (party.selected != 2 && (sides || (k >= HS_DIGIT_0 && k <= HS_DIGIT_9))) {
        bool carded = party.selected == 3;
        uint8_t *n = carded ? &who.cards : party.selected ? &who.children : &who.adults;
        int others = people() - *n, want = sides ? *n + way : (int)(k - HS_DIGIT_0);
        if (want < (carded || !others) || want > (carded ? people() : PEOPLE - others)) return APP_IGNORED;
        *n = (uint8_t)want;
    } else if (!ui_list_key(&party, k)) return APP_IGNORED;
    party_settle();
    return APP_DRAW;
}

static void party_draw(void)
{
    ui_title(T("Travellers"));
    ui_list_draw(&party, 1, party_row, NULL);
    ui_keys("Back", "Change", NULL);
}

// --- the last journeys ---

static struct last { char from[STATION_CODE], to[STATION_CODE]; } last[JOURNEYS];

static void load(void)
{
    static bool loaded;
    if (!loaded && store_load("trains", last, sizeof last) != sizeof last) memset(last, 0, sizeof last);
    loaded = true;
    for (int i = 0; i < JOURNEYS; ++i) last[i].from[CODE] = last[i].to[CODE] = 0;
}

static void save(void) { store_save("trains", last, sizeof last); }

void trains_drop(int i)
{
    load();
    memmove(last + i, last + i + 1, (size_t)(JOURNEYS - 1 - i) * sizeof *last);
    last[JOURNEYS - 1] = (struct last){0};
    save();
}

void trains_forget(void)
{
    memset(last, 0, sizeof last);
    save();
    from = to = NULL;
    store_save("travellers", "", 0);
    who = (struct travellers){ .adults = 1, .cards = 1 };
}

static void keep(void)
{
    struct last new = {0};
    code(from, new.from);
    code(to, new.to);
    load();
    int at = 0;
    while (at < JOURNEYS - 1 && memcmp(&last[at], &new, sizeof new)) ++at;
    memmove(last + 1, last, (size_t)at * sizeof *last);
    *last = new;
    save();
}

// A station that closed since isn't in the list any more.
const char *trains_last(int i)
{
    load();
    const char *there = *last[i].to && station(last[i].from) ? station(last[i].to) : NULL;
    return there ? name(there) : NULL;
}

// --- choosing one ---

static const char *found[FOUND];
static struct ui_list picks;
static char digits[PHONE_TYPED];
static bool going;                        // for To, and not for From
static bool first_time;                   // Back leaves, as the form wasn't there yet

static void add(const char *s)
{
    if (!s || picks.count == FOUND || s == (going ? from : to)) return;
    for (int i = 0; i < picks.count; ++i) if (found[i] == s) return;
    found[picks.count++] = s;
}

// First the names that begin so, then those with another word that does, then the letters of a timetable.
static void search(void)
{
    picks = (struct ui_list){0};
    load();
    for (int i = 0; i < JOURNEYS && !*digits; ++i) add(station(going ? last[i].to : last[i].from)), add(station(going ? last[i].from : last[i].to));
    for (int pass = 0; pass < 3 && picks.count < FOUND; ++pass) {
        const char *s = stations;
        for (int i = 0; i < STATIONS && picks.count < FOUND; ++i, s = after(s)) {
            char part[PHONE_NAME], letters[4];
            if (pass < 2 && !phone_matches(digits, name(s), "")) continue;
            if (!pass && *digits) {
                phone_matched(digits, name(s), part);
                if (strncmp(part, name(s), strlen(part))) continue;
            }
            snprintf(letters, sizeof letters, "%.3s", s);
            if (pass == 2 && (phone_matched(digits, letters, part), strcmp(part, letters))) continue;
            add(s);
        }
    }
}

static void pick(bool destination, enum handset_key first)
{
    page = PICK;
    going = destination;
    *digits = 0;
    if (first >= HS_DIGIT_2 && first <= HS_DIGIT_9) snprintf(digits, sizeof digits, "%d", first - HS_DIGIT_0);
    search();
}

static enum app_action pick_key(enum handset_key k)
{
    size_t n = strlen(digits);
    if (((k >= HS_DIGIT_2 && k <= HS_DIGIT_9) || (k == HS_DIGIT_0 && n)) && n < sizeof digits - 1) {
        digits[n] = (char)('0' + k - HS_DIGIT_0);
        digits[n + 1] = 0;
        search();
    } else if ((k == HS_BACK || k == HS_RIGHT_SOFT) && n) {
        phone_unmatch(digits, picks.count ? name(found[picks.selected]) : "");
        search();
    } else if (k == HS_BACK || k == HS_LEFT_SOFT || k == HS_LEFT) {
        if (first_time) return APP_BACK;
        page = FORM;
    } else if (!picks.count) return APP_IGNORED;
    else if (k == HS_OK || k == HS_RIGHT) {
        *(going ? &to : &from) = found[picks.selected];
        if (from && to) page = FORM, first_time = false;
        else pick(!to, HS_NONE);
    } else if (!ui_list_key(&picks, k)) return APP_IGNORED;
    return APP_DRAW;
}

static void pick_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->text = name(found[i]);
}

static void pick_draw(void)
{
    char part[PHONE_NAME];
    int y = UI_TOP + 3, h = FIELD_H - 5;
    ui_title(going ? T("Where to") : T("From|station"));
    ui_box(UI_PAD - 6, y, UI_W - 2*UI_PAD + 12, h, UI_LINE);
    ui_icon(UI_PAD, y + (h - 24)/2, UI_M, UI_ICON_SEARCH, UI_MUTED);
    if (*digits) phone_matched(digits, picks.count ? name(found[picks.selected]) : "", part);
    ui_text(UI_PAD + 32, y + (h - ui_height(UI_BODY))/2, UI_W - 2*UI_PAD - 34, UI_LEFT, UI_BODY, *digits ? UI_INK : UI_MUTED,
            *digits ? part : T("Station"));
    if (picks.count) ui_list_draw_in(&picks, 1, UI_TOP + FIELD_H, UI_BOTTOM, pick_row, NULL);
    else ui_text(0, 150, UI_W, UI_CENTRE, UI_BODY, UI_MUTED, T("Nothing found"));
    ui_keys("Back", picks.count ? "Choose" : NULL, *digits ? "Delete" : NULL);
}

// --- when ---

static int64_t clock_now(void) { return wall_clock(os_now()); }

static int today(void) { return when_today(clock_now()); }

static int minute_now(void)
{
    time_t seconds = (time_t)(clock_now() / 1000);
    struct tm t;
    localtime_r(&seconds, &t);
    return t.tm_hour*60 + t.tm_min;
}

// What is over becomes now, and the way back is never before the way there.
static void settle(void)
{
    int now = today();
    if (day < now) day = now, minute = NOW;
    if (day == now && minute != NOW && minute <= minute_now()) minute = NOW;
    if (day > now && minute == NOW) minute = MORNING;
    if (!back) return;
    int least = (minute == NOW ? minute_now() : minute) + STEP;
    if (back < day) back = day;
    if (back == day && back_minute < least) back_minute = (least + STEP - 1) / STEP * STEP;
    if (back_minute >= DAY_MIN) back_minute = MORNING, back = back > day ? back : day + 1;
}

static void step_day(int way)
{
    if (way < 0 && day == today()) return;
    day += way;
    settle();
}

static void step_back(int way)
{
    if (!back) {
        int start = (minute == NOW ? minute_now() : minute) / STEP * STEP + 4*60;
        back = start < DAY_MIN ? day : day + 1;
        back_minute = start < DAY_MIN ? start : MORNING;
    } else if (way < 0 && back == day) back = 0;
    else back += way;
    settle();
}

static void step_time(int *at, int way)
{
    int start = *at == NOW ? minute_now() : *at;
    start = way > 0 ? (start / STEP + 1) * STEP : (start + STEP - 1) / STEP * STEP - STEP;
    if (start < 0 || start >= DAY_MIN) return;
    *at = start;
    settle();
}

// --- digits for a day or a time, as the calendar takes them ---

static int pair(int i) { return (typed[2*i] - '0')*10 + typed[2*i + 1] - '0'; }

static bool type_done(enum row row)
{
    if (row == TIME || row == BACK_TIME) {
        *(row == TIME ? &minute : &back_minute) = pair(0)*60 + pair(1);
        settle();
        return true;
    }
    struct tm t = when_date(today());
    for (int year = t.tm_year; year < t.tm_year + 2; ++year) {
        struct tm want = { .tm_year = year, .tm_mon = pair(1) - 1, .tm_mday = pair(0) };
        int number = when_number(&want);
        struct tm real = when_date(number);
        if (real.tm_mday != want.tm_mday || real.tm_mon != want.tm_mon || number < (row == DAY ? today() : day)) continue;
        if (row == DAY) day = number;
        else if (back) back = number;
        else back = number, back_minute = 17*60;
        settle();
        return true;
    }
    return false;
}

static void type(enum row row, int digit, int64_t now)
{
    static const int most[2][2] = { { 31, 12 }, { 23, 59 } };
    bool time = row == TIME || row == BACK_TIME;
    size_t n = strlen(typed);
    if (n % 2 == 0 && digit*10 > most[time][n/2]) typed[n++] = '0';   // 9 can only be 09
    typed[n++] = (char)('0' + digit);
    typed[n] = 0;
    bool good = n % 2 || pair((int)n/2 - 1) <= most[time][n/2 - 1];
    if (good && n < 4) return;
    if (!good || !type_done(row)) note = time ? N_("No such time") : N_("No such date"), note_until = now + NOTE_MS;
    *typed = 0;
}

// "9" and "10" are whole hours. Half a date is dropped.
static void type_end(enum row row)
{
    size_t n = strlen(typed);
    if (n && (row == TIME || row == BACK_TIME)) {
        if (n == 1) typed[n++] = *typed, *typed = '0';
        while (n < 4) typed[n++] = '0';
        type_done(row);
    }
    *typed = 0;
}

// --- the form ---

static enum row row_of(int i) { return (enum row)(!back && i >= BACK_TIME ? i + 1 : i); }

static void find(void)
{
    struct journey j = { .day = day, .minute = minute == NOW ? minute_now() : minute, .back = back, .back_minute = back_minute, .who = who };
    code(from, j.from);
    code(to, j.to);
    keep();
    then(&j);
}

static enum app_action form_key(enum handset_key k, int64_t now)
{
    enum row row = row_of(form.selected);
    bool sets = row >= DAY && row <= BACK_TIME;
    settle();
    if (sets && k >= HS_DIGIT_0 && k <= HS_DIGIT_9) {
        type(row, k - HS_DIGIT_0, now);
        return APP_DRAW;
    }
    if (*typed && k == HS_BACK) {
        typed[strlen(typed) - 1] = 0;
        return APP_DRAW;
    }
    if (*typed) {
        type_end(row);
        if (k == HS_OK) return APP_DRAW;
    }
    int way = k == HS_LEFT ? -1 : 1;
    if (sets && (k == HS_LEFT || k == HS_RIGHT || k == HS_OK)) {
        if (row == DAY) step_day(way);
        else if (row == BACK && (back || way > 0)) step_back(way);
        else if (row == TIME) step_time(&minute, way);
        else if (row == BACK_TIME) step_time(&back_minute, way);
        return APP_DRAW;
    }
    if (k == HS_LEFT_SOFT) {
        const char *other = from;
        from = to;
        to = other;
    } else if (k == HS_BACK || k == HS_LEFT) return APP_BACK;
    else if (k == HS_OK || k == HS_RIGHT) {
        if (row == FIND) find();
        else if (row == WHO) page = TRAVELLERS, party = (struct ui_list){0}, party_settle();
        else pick(row == TO, HS_NONE);
    } else if (row <= TO && k >= HS_DIGIT_2 && k <= HS_DIGIT_9) pick(row == TO, k);
    else {
        form.count = back ? FIND + 1 : FIND;
        if (!ui_list_key(&form, k)) return APP_IGNORED;
    }
    return APP_DRAW;
}

static const char *day_text(char *out, int size, int number)
{
    if (number == today()) return T("Today");
    if (number == today() + 1) return T("Tomorrow");
    struct tm t = when_date(number);
    when_date_text(out, size, WHEN_DAY, &t);
    return out;
}

static void form_row(int i, struct ui_row *out, void *ctx)
{
    static char text[FIND + 1][40];
    char plain[32] = "";
    enum row row = row_of(i);
    (void)ctx;
    switch (row) {
    case FROM: out->text = T("From|station"); out->tag = name(from); return;
    case TO: out->text = T("To|station"); out->tag = name(to); return;
    case FIND: out->text = T("Find trains"); out->strong = true; return;
    case DAY: out->text = T("Date"); COPY(plain, day_text(plain, sizeof plain, day)); break;
    case TIME:
        out->text = T("Leave after");
        if (minute == NOW) COPY(plain, T("Now"));
        else when_time(plain, sizeof plain, when_moment(day, minute));
        break;
    case BACK:
        out->text = T("Return");
        COPY(plain, back ? day_text(plain, sizeof plain, back) : T("No"));
        break;
    case BACK_TIME: out->text = T("Return after"); when_time(plain, sizeof plain, when_moment(back, back_minute)); break;
    case WHO:
        out->text = T("Travellers");
        snprintf(text[i], sizeof text[i], card() ? "%d, %s" : "%d", people(), cards[card()].name);
        out->tag = text[i];
        return;
    }
    bool on = i == form.selected;
    if (on && *typed) {
        const char *digit = typed;
        strcpy(plain, row == TIME || row == BACK_TIME ? "__:__" : "__/__");
        for (char *c = plain; *c && *digit; ++c) if (*c == '_') *c = *digit++;
    }
    snprintf(text[i], sizeof text[i], on && !*typed ? "< %s >" : "%s", plain);
    out->tag = text[i];
}

static void form_draw(int64_t now)
{
    enum row row = row_of(form.selected);
    settle();
    form.count = back ? FIND + 1 : FIND;
    ui_title(T("Trains"));
    ui_list_draw(&form, 1, form_row, NULL);
    ui_keys("Swap|stations", *typed ? "Done" : row == FIND ? "Find" : row <= TO || row == WHO ? "Change" : "Later", NULL);
    if (note && now < note_until) ui_note(note);
}

// --- the app ---

static enum app_action key(enum handset_key k, int64_t now)
{
    if (page == PICK) return pick_key(k);
    if (page == TRAVELLERS) return party_key(k);
    bool said = note != NULL;
    note = NULL;
    enum app_action did = form_key(k, now);
    return did == APP_IGNORED && said ? APP_DRAW : did;
}

static void draw(int64_t now)
{
    if (page == PICK) pick_draw();
    else if (page == TRAVELLERS) party_draw();
    else form_draw(now);
}

// "Now" and "Today" have to follow the clock.
static int64_t next(int64_t now)
{
    if (page != FORM) return APP_IDLE;
    int64_t minute_on = now + 60000 - clock_now() % 60000;
    return note && note_until < minute_on ? note_until : minute_on;
}

static const struct app trains_app = { .name = N_("Trains"), .key = key, .draw = draw, .next = next };

static void start(void (*use)(const struct journey *j))
{
    then = use;
    note = NULL;
    *typed = 0;
    settle();
    page = FORM;
    who_load();
    form = (struct ui_list){ .count = back ? FIND + 1 : FIND, .selected = back ? FIND : FIND - 1 };
    app_go(&trains_app);
}

void trains_ask(enum handset_key first, void (*use)(const struct journey *j))
{
    load();
    to = NULL;
    from = station(last->from);
    day = back = 0;
    start(use);
    first_time = true;
    pick(true, first);
}

void trains_again(int i, void (*use)(const struct journey *j))
{
    load();
    const char *a = station(last[i].from), *b = station(last[i].to);
    // The same one again may be for another time of that day.
    if (a != from || b != to) day = back = 0;
    from = a;
    to = b;
    first_time = false;
    start(use);
}
