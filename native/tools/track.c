#define _GNU_SOURCE
#include "track.h"
#include "../find/find.h"
#include "lang.h"
#include "media.h"
#include "files-tool.h"
#include "notices.h"
#include "os.h"
#include "platform.h"
#include "text.h"
#include "trains.h"
#include "ui.h"
#include "wake.h"
#include "when.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
enum { DAY_MIN = 24*60, MINUTE = 60000, NOBODY_KNOWS = -1000000, NOT_THERE = -2000000 };
enum {
    EARLY = 60,                           // Minutes before it leaves, a ticket's train is followed
    REACH = 235, BACK = 119,              // How far the feed looks ahead and back, in minutes
    LOOK_MS = 250, NEAR_MS = MINUTE, FAR_MS = 150000, SEEN_MS = 30000, // How often to look for an answer, and to ask
    WOKEN_MS = 20000,                     // So long the phone may take to find a network
    LATE = 3, LATER = 5,                  // From so many minutes a train counts as late, and more are worth a word
    LANDS = 5, KEY_LEAST = 16
};

// --- what is kept ---

static struct saved {
    struct trip trip;                     // No legs: nothing is followed
    int32_t at;                           // The leg that goes on or comes next
    int64_t done;                         // When the one began that the owner ended, so that it doesn't begin again
} saved;
static char key[FIND_KEY];
static bool loaded;

static void load(void)
{
    if (loaded) return;
    loaded = true;
    bool good = store_load("journey", &saved, sizeof saved) == sizeof saved && saved.trip.legs >= 0 && saved.trip.legs <= LEGS &&
                saved.at >= 0 && (!saved.trip.legs || saved.at < saved.trip.legs);
    if (!good) saved = (struct saved){0};
    int n = store_load("rail-key", key, sizeof key - 1);
    key[n > 0 ? n : 0] = 0;
}
static void save(void) { store_save("journey", &saved, sizeof saved); }

// --- times, in minutes after the midnight before the journey ---

static int64_t moment(const struct trip *t, int minute) { return when_moment(t->day + minute / DAY_MIN, minute % DAY_MIN); }
static int minute_at(const struct trip *t, int64_t wall)
{
    time_t seconds = (time_t)(wall / 1000);
    struct tm now;
    localtime_r(&seconds, &now);
    return (when_today(wall) - t->day) * DAY_MIN + now.tm_hour * 60 + now.tm_min;
}
int64_t track_start(const struct trip *t) { return moment(t, t->leg[0].leave); }
int64_t track_end(const struct trip *t) { return moment(t, t->leg[t->legs - 1].arrive); }

// "09:12" as the one that is nearest to the other
static int near(const char *time, int to)
{
    if (!isdigit((unsigned char)*time) || strlen(time) != 5) return *time == 'x' ? NOT_THERE : NOBODY_KNOWS;
    int minute = atoi(time) * 60 + atoi(time + 3);
    while (minute < to - DAY_MIN/2) minute += DAY_MIN;
    while (minute > to + DAY_MIN/2) minute -= DAY_MIN;
    return minute;
}

static const char *clock_at(const struct trip *t, int minute, char out[16])
{
    *out = 0;
    if (minute > NOBODY_KNOWS) when_time(out, 16, moment(t, minute));
    return out;
}

// --- what the feed says ---

enum { STOPS = 40, CHOICES = 10 };
struct stop { char name[40]; int time, now; bool was; };
static struct live {                      // Of the leg that goes on, and of the one after it
    bool known, off, bus, gone, landed;   // off: cancelled. gone: it left, and landed: it's there
    int leave, arrive;                    // As expected now
    char platform[8], lands[8];           // Where it leaves, and where it arrives
    char company[40], ends[40], why[160];
    struct stop stop[STOPS];
    int stops;
} live[2];
static struct { char platform[8]; int late; bool off, lands, missed, refused; } told;  // What the owner heard of this leg
static struct choice { int leave, now, arrive; bool off; char platform[8], company[40], ends[40]; } choice[CHOICES];
static int choices;
static char from[4], to[4];               // Of those

static enum { NOTHING, LEG, LEG_AFTER, BOARD } asked;
static bool landing, quiet, refused, offline, chosen_known;
static int64_t ask_at, woken_until, tickets_at;
static int after_at;                      // Turns until the next leg is asked about as well

static const struct leg *leg(int i) { return &saved.trip.leg[saved.at + i]; }
static bool online(void) { return ui_status.wifi > 0 || ui_status.network; }

static void begin(int i)
{
    live[i] = (struct live){0};
    if (saved.at + i >= saved.trip.legs) return;
    live[i].leave = leg(i)->leave;
    live[i].arrive = leg(i)->arrive;
}

static void ask(char what, const char *a, const char *b, const char *time, int offset, int64_t now)
{
    char words[FIND_KEY + 64];
    snprintf(words, sizeof words, "%c %s %s %s %d 120 %s", what, a, b, time, offset, key);
    find_trains(words);
    ask_at = now;
}

// False if it's too early for that, or too late.
static bool ask_leg(int i, int64_t now)
{
    const struct leg *l = leg(i);
    struct live *v = &live[i];
    int at = minute_at(&saved.trip, wall_clock(now));
    // Once it has left, only the station where it arrives knows it.
    landing = v->gone || (v->leave > NOBODY_KNOWS && at >= v->leave);
    int planned = landing ? l->arrive : l->leave, offset = planned - at - 1;
    if (offset > REACH || offset < -4*60) return false;
    char time[24];
    snprintf(time, sizeof time, "%02d:%02d", l->leave / 60 % 24, l->leave % 60);
    asked = i ? LEG_AFTER : LEG;
    ask(landing ? 'a' : 'd', l->from, l->to, time, offset > BACK ? BACK : offset < -BACK ? -BACK : offset, now);
    return true;
}

// The train that left at this time, and its stops. False if it isn't there.
static bool take_leg(struct live *v, const struct leg *l, char *answer)
{
    char *f[10], time[24];
    bool found = false;
    snprintf(time, sizeof time, "%02d:%02d", l->leave / 60 % 24, l->leave % 60);
    while (find_line(&answer, f, 10)) {
        if (*f[0] == 'T') {
            if (found) break;
            if (strcmp(f[1], time)) continue;
            found = v->known = true;
            v->stops = 0;
            v->leave = near(f[2], l->leave);
            v->arrive = near(f[4], l->arrive);
            v->off = *f[6] == 'x' || v->leave == NOT_THERE || v->arrive == NOT_THERE;
            v->bus = *f[6] == 'b';
            if (landing) COPY(v->lands, f[5]);
            else COPY(v->platform, f[5]);
            COPY(v->company, f[7]);
            COPY(v->ends, f[8]);
            COPY(v->why, f[9]);
            if (!landing) v->gone = false;
        } else if (found && *f[0] == 'S' && v->stops < STOPS) {
            struct stop *s = &v->stop[v->stops];
            COPY(s->name, f[2]);
            s->time = near(f[3], v->stops ? s[-1].time : l->leave);
            s->now = near(f[4], s->time > NOBODY_KNOWS ? s->time : l->leave);
            s->was = *f[5] == '1';
            if (!v->stops++ && landing) v->gone = s->was;
        }
    }
    return found;
}

static void take_board(char *answer)
{
    char *f[10];
    int now = minute_at(&(struct trip){ .day = when_today(wall_clock(os_now())) }, wall_clock(os_now()));
    choices = 0;
    while (find_line(&answer, f, 10) && choices < CHOICES) {
        struct choice *c = &choice[choices];
        if (*f[0] != 'T') continue;
        c->leave = near(f[1], now);
        if (c->leave == NOBODY_KNOWS) continue;
        c->now = near(f[2], c->leave);
        c->arrive = near(f[3], c->leave);
        c->off = *f[6] == 'x';
        COPY(c->platform, f[5]);
        COPY(c->company, f[7]);
        COPY(c->ends, f[8]);
        if (c->arrive > NOBODY_KNOWS) ++choices;
    }
    chosen_known = true;
}

// --- the notice of what goes on ---

static int late_by(int expected, int planned) { return expected > NOBODY_KNOWS ? expected - planned : 0; }

static void sentence(char *out, size_t size, const char *a, const char *b)
{
    snprintf(out, size, "%s%s%s", a, *a && *b ? " \u00b7 " : "", b);
}

// What matters now, in a few words: a title that says nothing about the owner, more about it, and the time that counts
static void words(struct live_notice *n)
{
    const struct leg *l = leg(0);
    const struct live *v = &live[0];
    const char *there = station_name(l->to);
    char late[40] = "", rest[64];
    int by = v->gone ? late_by(v->arrive, l->arrive) : late_by(v->leave, l->leave);
    bool delayed = by >= LATE || (!v->gone && v->leave == NOBODY_KNOWS);
    if (by >= LATE) snprintf(late, sizeof late, T("%d min late"), by);
    if (!v->gone) {
        snprintf(rest, sizeof rest, T("To %s"), there ? there : l->to);
        if (v->off) COPY(n->title, T("Train cancelled"));
        else if (*v->platform) snprintf(n->title, sizeof n->title, T("Platform %s"), v->platform);
        else COPY(n->title, delayed ? T("Train delayed") : v->known ? T("Train on time") : T("Next train"));
        if (!v->off) clock_at(&saved.trip, v->leave, n->tag);
    } else {
        bool last = saved.at + 1 == saved.trip.legs;
        const struct live *w = &live[1];
        COPY(rest, there ? there : l->to);
        COPY(n->title, last ? T("Arrival") : T("Change|trains"));
        if (!last && w->off) COPY(late, T("Next train cancelled"));
        else if (!last && *w->platform) snprintf(late, sizeof late, T("Platform %s"), w->platform);
        clock_at(&saved.trip, v->arrive, n->tag);
    }
    if (refused) COPY(late, T("Key refused"));
    sentence(n->text, sizeof n->text, rest, late);
}

// The owner hears of a platform, of a delay, and that it's time to get up. Not of what they just looked at.
static void say(int64_t now)
{
    struct live_notice n = { .tool = "trains", .arg = TRACK_ARG };
    const struct live *v = &live[0];
    int at = minute_at(&saved.trip, wall_clock(now)), late = v->leave == NOBODY_KNOWS ? told.late : late_by(v->leave, leg(0)->leave);
    bool tell = false;
    words(&n);
    if (!v->gone) {
        tell = (v->off && !told.off) || (!v->off && *v->platform && strcmp(v->platform, told.platform)) || abs(late - told.late) >= LATER ||
               (late >= LATE) != (told.late >= LATE);
        if (tell) told.late = late, told.off = v->off;
        COPY(told.platform, v->platform);
    } else {
        bool missed = live[1].off || (saved.at + 1 < saved.trip.legs && live[1].leave > NOBODY_KNOWS && v->arrive > live[1].leave);
        tell = (v->arrive > NOBODY_KNOWS && v->arrive - at <= LANDS && !told.lands) || (missed && !told.missed);
        told.lands |= v->arrive > NOBODY_KNOWS && v->arrive - at <= LANDS;
        told.missed = missed;
    }
    if (refused) tell = !told.refused;
    told.refused = refused;
    live_show(&n, tell && !quiet);
    quiet = false;
}

// --- following ---

static void follow(const struct trip *t, bool by_hand)
{
    saved.trip = *t;
    saved.at = 0;
    saved.done = 0;
    save();
    begin(0);
    begin(1);
    memset(&told, 0, sizeof told);
    quiet = by_hand;
    offline = refused = false;              // Each journey tries the key anew
    ask_at = 0;
    after_at = 0;
    if (asked == LEG || asked == LEG_AFTER) find_trains(""), asked = NOTHING;
}

static void end(void)
{
    if (asked == LEG || asked == LEG_AFTER) find_trains(""), asked = NOTHING;
    saved.done = track_start(&saved.trip);
    saved.trip.legs = 0;
    saved.at = 0;
    save();
    live_end("trains");
    tickets_at = 0;
}

const struct trip *track_trip(void)
{
    load();
    return saved.trip.legs ? &saved.trip : NULL;
}
bool track_busy(void) { return asked != NOTHING || os_now() < woken_until; }

void track_forget(void)
{
    load();
    if (saved.trip.legs) end();
    *key = 0;
    store_save("rail-key", "", 0);
}

void track_learnt(void) { tickets_at = 0; }

static bool shown(void)
{
    const struct phone *s = os_phone();
    return s && s->page == APP && s->app[0] == &journey_app && !s->closed && !s->locked;
}

// True once it's over.
static bool move_on(int64_t now)
{
    struct live *v = &live[0];
    const struct leg *l = leg(0);
    int at = minute_at(&saved.trip, wall_clock(now));
    int leave = v->leave > NOBODY_KNOWS ? v->leave : l->leave, arrive = v->arrive > NOBODY_KNOWS ? v->arrive : l->arrive;
    if (v->off) return at > l->arrive;
    // Without a word from the feed the clock has to do.
    if (!v->gone && (v->known ? offline && at >= leave + LATER && v->leave > NOBODY_KNOWS : at > leave)) v->gone = true;
    if (!v->gone) return at > l->leave + 3*60;
    if (!v->landed && at < arrive + 2) return false;
    if (saved.at + 1 == saved.trip.legs) return true;
    ++saved.at;
    save();
    live[0] = live[1];
    begin(1);
    memset(&told, 0, sizeof told);
    // What the page already said of this train isn't news.
    COPY(told.platform, live[0].platform);
    told.late = late_by(live[0].leave, leg(0)->leave);
    told.refused = refused;
    after_at = 0;
    return false;
}

static void answered(int64_t now)
{
    char *answer = NULL;
    enum find_state state = find_trains_look(&answer);
    if (state == FIND_BUSY) return;
    int what = asked;
    asked = NOTHING;
    woken_until = 0;
    offline = state != FIND_DONE;
    refused = !offline && *answer == 'R';
    if (offline) return;
    if (refused) {
        // From here on the clock has to do. What was known gets old.
        if (!saved.trip.legs) return;
        begin(0);
        begin(1);
        say(now);
        return;
    }
    if (what == BOARD) {
        take_board(answer);
        return;
    }
    if (!saved.trip.legs) return;
    int i = what == LEG_AFTER;
    struct live *v = &live[i];
    int at = minute_at(&saved.trip, wall_clock(now));
    if (!take_leg(v, leg(i), answer)) {
        if (landing && v->arrive > NOBODY_KNOWS && at >= v->arrive - 1) v->landed = true;
        else if (!landing && at >= leg(i)->leave && v->known) v->gone = true;
        if (!landing && v->gone) v->leave = v->leave > NOBODY_KNOWS ? v->leave : at;
    }
    if (!move_on(now)) say(now);
    else end();
}

// How long until the next question. Most when nothing happens soon.
static int pace(int64_t now)
{
    if (shown()) return SEEN_MS;
    int at = minute_at(&saved.trip, wall_clock(now)), soon = live[0].gone ? live[0].arrive : live[0].leave;
    return soon > NOBODY_KNOWS && abs(soon - at) > 15 ? FAR_MS : NEAR_MS;
}

// The phone sleeps in between. It wakes some minutes before the train and before the station.
static void wake(int64_t now)
{
    static const int before[] = { 30, 15, 8, 3 };
    int64_t wall = wall_clock(now), first = 0;
    if (saved.trip.legs) {
        for (int i = 0; i < 2 && saved.at + i < saved.trip.legs; ++i)
            for (int k = 0; k < COUNT(before); ++k)
                for (int lands = 0; lands < 2; ++lands) {
                    int minute = lands ? live[i].arrive : live[i].leave;
                    if (minute <= NOBODY_KNOWS) minute = lands ? leg(i)->arrive : leg(i)->leave;
                    int64_t then = moment(&saved.trip, minute - before[k]);
                    if (then > wall && (!first || then < first)) first = then;
                }
    } else if (tickets_at > now && tickets_at != APP_IDLE) first = wall + tickets_at - now;
    wake_want(WAKE_TRAIN, first);
}

// A ticket for certain trains begins by itself.
static void from_tickets(int64_t now, int64_t wall)
{
    struct trip t;
    if (now < tickets_at) return;
    tickets_at = APP_IDLE;
    if (!*key || !tickets_next(&t, wall)) return;
    int64_t begins = track_start(&t) - EARLY * (int64_t)MINUTE;
    if (track_start(&t) == saved.done) tickets_at = now + track_end(&t) - wall + MINUTE;
    else if (wall < begins) tickets_at = now + begins - wall;
    else follow(&t, false);
}

void track_tick(int64_t now)
{
    static int64_t before;
    int64_t wall = wall_clock(now);
    load();
    if (wall <= 0) return;
    // The phone slept, or somebody set the clock: what was due by the one that stops is due by the other now.
    if (before && llabs(wall - now - before) > 5000) {
        tickets_at = 0;
        ask_at = 0;
        if (saved.trip.legs && *key && !refused) woken_until = now + WOKEN_MS;
    }
    before = wall - now;
    if (asked) answered(now);
    if (!saved.trip.legs) from_tickets(now, wall);
    if (!saved.trip.legs) {
        wake(now);
        return;
    }
    if (!live[0].leave && !live[0].arrive) begin(0), begin(1);      // after a start of the phone
    if (!asked && move_on(now)) {
        end();
        return;
    }
    if (!asked && *key && !refused && online() && (!ask_at || now >= ask_at + pace(now))) {
        // The train after a change gets a question of its own, less often.
        bool second = saved.at + 1 < saved.trip.legs && ask_at && after_at-- <= 0;
        if (second) after_at = 2;
        if ((!second || !ask_leg(1, now)) && !ask_leg(0, now)) ask_at = now;
    }
    if (refused && !asked && now >= ask_at + NEAR_MS) ask_at = now, say(now);
    wake(now);
}

int64_t track_next(int64_t now)
{
    if (asked) return now + LOOK_MS;
    if (!saved.trip.legs) return tickets_at;
    if (!*key) return now + NEAR_MS;
    if (refused) return ask_at + NEAR_MS;
    int64_t due = ask_at ? ask_at + pace(now) : now;
    return !online() ? now + NEAR_MS : due > now ? due : now;
}

// --- the page ---

static enum { WAY, TRAINS, KEY, TYPING, READING } page;
static struct trip seen;                  // What the page shows. Maybe one that isn't followed yet
static struct ui_list list, ways;
static struct ui_editor editor;
static char typed[FIND_KEY], file[MEDIA_PATH];
static const char *trouble;               // Of the key
static int top, spots, fits;
static bool moved;                        // The owner scrolled
static bool choosing;                     // There's no journey yet, only from and to

static bool following(void) { return saved.trip.legs && !memcmp(&seen, &saved.trip, sizeof seen); }

static void ask_board(int64_t now)
{
    if (!*key || asked) return;
    asked = BOARD;
    ask('d', from, to, "-", 0, now);
}

static void board_start(const char *a, const char *b)
{
    COPY(from, a);
    COPY(to, b);
    if (asked) find_trains(""), asked = NOTHING;
    choices = 0;
    chosen_known = false;
    list = (struct ui_list){0};
    page = TRAINS;
    ask_board(os_now());
}

void track_open(const struct trip *t)
{
    load();
    int64_t wall = wall_clock(os_now());
    seen = *t;
    if (!following() && track_start(t) - wall < (REACH - 5) * (int64_t)MINUTE && track_end(t) + 3*60*(int64_t)MINUTE > wall) follow(t, true);
    choosing = false;
    app_go(&journey_app);
}

void track_choose(const char *a, const char *b)
{
    load();
    seen = (struct trip){0};
    choosing = true;
    board_start(a, b);
    app_go(&journey_app);
}

static void open(int64_t now)
{
    (void)now;
    load();
    if (refused) refused = false, ask_at = 0; // Perhaps the key is good by now, since the approval takes days
    top = 0;
    moved = false;
    trouble = NULL;
    if (choosing) page = *key ? TRAINS : KEY;
    else {
        page = WAY;
        if (!seen.legs && saved.trip.legs) seen = saved.trip;
    }
    ways = (struct ui_list){ .count = 2 };
}

static void show(const char *arg)
{
    (void)arg;
    seen = saved.trip;
    choosing = false;
    page = WAY;
}

// --- the stations on the way ---

static struct spot {
    const char *name;                     // NULL for the minutes of a change, which are in `time`
    int time, now;
    bool was, next, risky;
    const char *platform;
} spot[STOPS + 4*LEGS];

static void add(struct spot s) { if (spots < COUNT(spot)) spot[spots++] = s; }

static const char *named(const char *code)
{
    const char *name = station_name(code);
    return name ? name : code;
}

static void gather(int64_t now)
{
    bool on = following(), waits = false;
    spots = 0;
    for (int i = 0; i < seen.legs; ++i) {
        const struct leg *l = &seen.leg[i];
        const struct live *v = on && i >= saved.at && i < saved.at + 2 ? &live[i - saved.at] : NULL;
        bool over = on ? i < saved.at : wall_clock(now) > moment(&seen, l->arrive);
        int leave = v ? v->leave : l->leave, arrive = v ? v->arrive : l->arrive;
        if (i) {
            bool sure = !(v && v->off) && leave > NOBODY_KNOWS && spot[spots - 1].now > NOBODY_KNOWS;
            int room = sure ? leave - spot[spots - 1].now : NOBODY_KNOWS;
            add((struct spot){ .time = room, .was = over || (v && v->gone), .risky = on && !over && sure && room < 3 });
        }
        bool gone = over || (v && v->gone);
        int first = spots;
        add((struct spot){ named(l->from), l->leave, v && v->off ? NOT_THERE : leave, gone, false, false, v ? v->platform : "" });
        for (int k = 1; v && v == &live[0] && k + 1 < v->stops; ++k)
            add((struct spot){ v->stop[k].name, v->stop[k].time, v->stop[k].now, v->stop[k].was, false, false, "" });
        add((struct spot){ named(l->to), l->arrive, v && v->off ? NOT_THERE : arrive, over, false, false, v ? v->lands : "" });
        for (int k = first; k < spots && on && !waits; ++k) if (!spot[k].was) spot[k].next = waits = true;
    }
}

// Returns the y below it.
static int head_draw(int64_t now)
{
    struct live_notice n = {0};
    char second[120] = "", time[16], what[80] = "";
    const int bold = ui_height(UI_BOLD), small = ui_height(UI_SMALL), high = bold + 2*small + 12, w = UI_W - 2*UI_PAD;
    const struct live *v = &live[0];
    int64_t wall = wall_clock(now);
    if (following()) {
        words(&n);
        int by = v->gone ? late_by(v->arrive, leg(0)->arrive) : late_by(v->leave, leg(0)->leave);
        if (v->off) COPY(second, T("Choose another train."));
        else if (by >= LATE) snprintf(second, sizeof second, T("%d min late"), by);
        else if (v->known && v->leave > NOBODY_KNOWS) COPY(second, T("On time"));
        if (*v->company) sentence(what, sizeof what, v->ends, v->company);
        else if (*key && !refused && !offline && asked) COPY(what, T("Searching"));
        if (!*key || refused) COPY(second, !*key ? T("Live times need a key.") : T("Key refused"));
        else if (offline || !online()) COPY(second, T("No connection"));
        else if (!v->known && !asked && ask_at) COPY(second, T("No live times for this train"));
    } else {
        struct tm date = when_date(seen.day);
        when_date_text(n.title, sizeof n.title, WHEN_DAY, &date);
        clock_at(&seen, seen.leg[0].leave, n.tag);
        if (!*key) COPY(second, T("Live times need a key."));
        else if (track_start(&seen) > wall) {
            when_time(time, sizeof time, track_start(&seen) - EARLY * (int64_t)MINUTE);
            snprintf(second, sizeof second, T("Live from %s"), time);
        }
    }
    int tag = ui_width(UI_BOLD, n.tag);
    ui_fill(0, UI_TOP, UI_W, high, UI_SELECT);
    int y = UI_TOP + 5;
    ui_text(UI_W - UI_PAD - tag - 1, y, tag + 1, UI_RIGHT, UI_BOLD, UI_ON_SELECT, n.tag);
    ui_text(UI_PAD, y, w - tag - 8, UI_LEFT, UI_BOLD, UI_ON_SELECT, n.title);
    y += bold;
    ui_text(UI_PAD, y, w, UI_LEFT, UI_SMALL, UI_ON_SELECT, second);
    ui_text(UI_PAD, y + small, w, UI_LEFT, UI_SMALL, UI_ON_SELECT, what);
    return UI_TOP + high;
}

static const char *spot_time(const struct spot *s, char out[16]) { return clock_at(&seen, s->now > NOBODY_KNOWS ? s->now : s->time, out); }

// Times as far as `line`, where the way goes down, and the names after it
static void spot_draw(const struct spot *s, int line, int y, int h, bool first, bool last)
{
    const int LINE_X = line, NAME_X = line + 16;
    char time[16], text[32];
    const int body = ui_height(UI_BODY), small = ui_height(UI_SMALL), middle = y + h/2;
    ui_fill(LINE_X - 1, first ? middle : y, 2, (last ? middle : y + h) - (first ? middle : y), UI_LINE);
    if (!s->name) {
        if (s->time == NOBODY_KNOWS) return;
        snprintf(text, sizeof text, T("%d min"), s->time);
        ui_text(NAME_X, y + (h - small)/2, UI_W - UI_PAD - NAME_X, UI_LEFT, UI_SMALL, s->risky ? UI_ALERT : UI_MUTED, text);
        return;
    }
    bool off = s->now == NOT_THERE, late = s->now > NOBODY_KNOWS && s->now - s->time >= LATE;
    enum ui_tone tone = s->was ? UI_MUTED : UI_INK;
    spot_time(s, time);
    ui_text(0, y + (h - body)/2, LINE_X - 13, UI_RIGHT, UI_BODY, off || late || s->now == NOBODY_KNOWS ? UI_ALERT : tone, time);
    if (s->next) {
        ui_fill(LINE_X - 9, middle - 9, 18, 18, UI_BG);
        ui_icon(LINE_X - 8, middle - 8, UI_S, UI_ICON_TRAIN, UI_ACCENT);
    } else {
        ui_fill(LINE_X - 4, middle - 4, 8, 8, s->was ? UI_MUTED : UI_ACCENT);
        if (!s->was) ui_fill(LINE_X - 2, middle - 2, 4, 4, UI_BG);
    }
    int w = 0;
    // The platform in a box, as on the signs. That a whole train is cancelled is said above.
    if (off && !live[0].off) {
        w = ui_width(UI_SMALL, T("Cancelled")) + 1;
        ui_text(UI_W - UI_PAD - w, y + (h - small)/2, w, UI_RIGHT, UI_SMALL, UI_ALERT, T("Cancelled"));
    } else if (*s->platform && !off) {
        w = ui_width(UI_SMALL, s->platform) + 10;
        ui_box(UI_W - UI_PAD - w, y + 2, w, h - 4, tone);
        ui_text(UI_W - UI_PAD - w, y + (h - small)/2, w, UI_CENTRE, UI_SMALL, tone, s->platform);
    }
    if (w) w += 6;
    w = UI_W - UI_PAD - NAME_X - w;
    enum ui_font font = ui_width(UI_BODY, s->name) > w ? UI_SMALL : UI_BODY;
    ui_text(NAME_X, y + (h - ui_height(font))/2, w, UI_LEFT, font, s->next ? UI_ACCENT : tone, s->name);
}

static void way_draw(int64_t now)
{
    if (!following() && saved.trip.legs && !seen.legs) seen = saved.trip;
    ui_title(T("Journey"));
    if (!seen.legs) {
        ui_empty(UI_ICON_TRAIN, "No journey", NULL);
        ui_keys("Back", NULL, NULL);
        return;
    }
    gather(now);
    int y = head_draw(now), h = ui_height(UI_BODY) + 6;
    if (following() && *live[0].why && !live[0].gone) {
        ui_para(UI_PAD, y + 4, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, UI_ALERT, live[0].why);
        y += 4 + ui_para_height(UI_W - 2*UI_PAD, UI_SMALL, live[0].why);
    }
    y += 4;
    fits = (UI_BOTTOM - y) / h;
    if (!moved) for (int i = top = 0; i < spots; ++i) if (spot[i].next) top = i - 1;
    if (top > spots - fits) top = spots - fits;
    if (top < 0) top = 0;
    int times = 0;
    for (int i = 0; i < spots; ++i) {
        char time[16];
        int w = spot[i].name ? ui_width(UI_BODY, spot_time(&spot[i], time)) : 0;
        if (w > times) times = w;
    }
    for (int i = top; i < spots && i < top + fits; ++i) spot_draw(&spot[i], UI_PAD + times + 14, y + (i - top)*h, h, !i, i + 1 == spots);
    if (spots > fits) ui_scroll(y, UI_BOTTOM, top, fits, spots);
    ui_keys("Back", !*key || refused ? "Key|password" : "Trains", following() ? "Stop" : NULL);
}

static enum app_action way_key(enum handset_key k)
{
    switch (k) {
    case HS_BACK: case HS_LEFT: case HS_LEFT_SOFT: return APP_BACK;
    case HS_UP: case HS_DOWN:
        if (k == HS_UP ? !top : top + fits >= spots) return APP_IGNORED;
        top += k == HS_UP ? -1 : 1;
        moved = true;
        return APP_DRAW;
    case HS_RIGHT_SOFT:
        if (!following()) return APP_IGNORED;
        end();
        return APP_BACK;
    case HS_OK: case HS_RIGHT: {
        if (!seen.legs) return APP_IGNORED;
        const struct leg *l = &seen.leg[following() ? saved.at : 0];
        if (!*key || refused) page = KEY;
        else board_start(l->from, l->to);
        return APP_DRAW;
    }
    default: return APP_IGNORED;
    }
}

// --- choosing a train ---

static void train_row(int i, struct ui_row *out, void *ctx)
{
    static char text[40], detail[120], tag[24];
    const struct choice *c = &choice[i];
    const struct trip today = { .day = when_today(wall_clock(os_now())) };
    char a[16], b[16], where[24] = "", goes[90];
    int late = late_by(c->now, c->leave);
    (void)ctx;
    snprintf(text, sizeof text, "%s \u2013 %s", clock_at(&today, c->leave, a), clock_at(&today, c->arrive, b));
    if (*c->platform) snprintf(where, sizeof where, T("Platform %s"), c->platform);
    sentence(goes, sizeof goes, where, c->ends);
    sentence(detail, sizeof detail, goes, c->company);
    if (ui_width(UI_SMALL, detail) > UI_W - 2*UI_PAD) COPY(detail, goes);
    *tag = 0;
    if (late >= LATE) {
        char minutes[16];
        snprintf(minutes, sizeof minutes, T("%d min"), late);
        snprintf(tag, sizeof tag, "+%s", minutes);
    } else if (c->now == NOBODY_KNOWS && !c->off) COPY(tag, T("Late|train"));
    out->text = text;
    out->detail = detail;
    out->tag = c->off ? T("Cancelled") : *tag ? tag : NULL;
    out->dim = c->off;
}

static void trains_draw(void)
{
    char title[90];
    snprintf(title, sizeof title, T("To %s"), named(to));
    ui_title(title);
    list.count = choices;
    if (choices) ui_list_draw(&list, 2, train_row, NULL);
    else if (refused) ui_empty(UI_ICON_WARNING, "Key refused", T("National Rail refuses the key."));
    else if (offline) ui_empty(UI_ICON_WARNING, "No connection", T("Check Wi-Fi or mobile data."));
    else if (chosen_known) ui_empty(UI_ICON_TRAIN, "No trains", T("None goes there without a change in the next two hours."));
    else ui_empty(UI_ICON_TRAIN, "Searching", NULL);
    ui_keys("Back", choices ? "Follow" : refused ? "Key|password" : NULL, NULL);
}

static enum app_action trains_key(enum handset_key k, int64_t now)
{
    if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) {
        if (asked == BOARD) find_trains(""), asked = NOTHING;
        if (choosing) return APP_BACK;
        page = WAY;
        return APP_DRAW;
    }
    if (ui_list_key(&list, k)) return APP_DRAW;
    if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
    if (refused) {
        page = KEY;
        return APP_DRAW;
    }
    if (!choices) return APP_IGNORED;
    const struct choice *c = &choice[list.selected];
    struct trip t = { .day = when_today(wall_clock(now)), .legs = 1 };
    COPY(t.leg[0].from, from);
    COPY(t.leg[0].to, to);
    t.leg[0].leave = (int16_t)c->leave;
    t.leg[0].arrive = (int16_t)c->arrive;
    // The trains after a change stay as they were.
    if (!choosing && seen.legs) {
        int at = following() ? saved.at : 0, shift = (t.day - seen.day) * DAY_MIN;
        for (int i = at + 1; i < seen.legs; ++i) {
            t.leg[t.legs] = seen.leg[i];
            t.leg[t.legs].leave = (int16_t)(t.leg[t.legs].leave - shift);
            t.leg[t.legs].arrive = (int16_t)(t.leg[t.legs].arrive - shift);
            ++t.legs;
        }
    }
    follow(&t, true);
    seen = t;
    choosing = moved = false;
    page = WAY;
    return APP_DRAW;
}

// --- the key ---

static void use_key(const char *s, size_t n)
{
    memcpy(key, s, n);
    key[n] = 0;
    store_save("rail-key", key, (int)n);
    refused = offline = false;
    trouble = NULL;
    ask_at = 0;
    tickets_at = 0;
    if (choosing) board_start(from, to);
    else page = WAY;
}

// The longest row of its letters that looks like a key. A file may say more than that.
static bool key_in(const char *s)
{
    const char *best = NULL;
    size_t most = 0;
    for (; *s; ++s) {
        size_t n = strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-");
        if (n > most) best = s, most = n;
        if (n) s += n - 1;
    }
    if (most < KEY_LEAST || most >= sizeof key) return false;
    use_key(best, most);
    return true;
}

static void file_chosen(const char *path)
{
    COPY(file, path);
    page = READING;
}

static void key_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->text = i ? T("Type the key") : T("Choose a text file");
}

static void key_draw(void)
{
    int y = ui_list_top(2);
    ui_title(T("Live train times"));
    ui_para(UI_PAD, UI_TOP + 8, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, trouble ? UI_ALERT : UI_INK,
            trouble ? T(trouble) : T("From National Rail. Subscribe for free to Live Arrival and Departure Boards on raildata.org.uk, and save "
                                     "the key here as a text file."));
    ui_list_draw_in(&ways, 1, y, UI_BOTTOM, key_row, NULL);
    ui_keys("Back", "Choose", NULL);
}

static enum app_action key_key(enum handset_key k)
{
    if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) {
        trouble = NULL;
        if (choosing) return APP_BACK;
        page = WAY;
    } else if (ui_list_key(&ways, k)) return APP_DRAW;
    else if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
    else if (!ways.selected) media_pick_file(file_chosen);
    else {
        *typed = 0;
        ui_editor_open(&editor, typed, sizeof typed);
        editor.mode = UI_LOWER;
        page = TYPING;
    }
    return APP_DRAW;
}

static enum app_action type_key(enum handset_key k, int64_t now)
{
    switch (ui_editor_key(&editor, k, now)) {
    case UI_EDIT_CANCEL: page = KEY; return APP_DRAW;
    case UI_EDIT_DONE:
        if (!key_in(typed)) editor.error = T("That's too short for a key.");
        return APP_DRAW;
    case UI_EDIT_CHANGED: editor.error = NULL; return APP_DRAW;
    case UI_EDIT_IGNORED: break;
    }
    return APP_IGNORED;
}

static void type_draw(void)
{
    ui_title(T("Type the key"));
    ui_editor_draw(&editor, UI_TOP + 12, 40);
    ui_editor_hint(&editor, UI_TOP + 60);
    ui_keys("Back", "Save", "Delete");
}

static void read_draw(void)
{
    struct media_part part = { .zoom = 1, .w = UI_W, .h = UI_W };
    COPY(part.path, file);
    media_show(&part);
    const struct media_view *v = media_view();
    ui_title(T("Live train times"));
    ui_empty(UI_ICON_KEY, "Opening", NULL);
    ui_keys("Back", NULL, NULL);
    if (v->busy || v->state == MEDIA_WAITING || strcmp(v->part.path, file)) return;
    bool good = v->state == MEDIA_SHOWN && v->form == MEDIA_AS_TEXT && v->text && key_in(v->text);
    media_close();
    if (!good) page = KEY, trouble = N_("There's no key in that file. Choose the text file that you saved it to.");
}

// --- the app ---

static enum app_action pressed(enum handset_key k, int64_t now)
{
    switch (page) {
    case WAY: return way_key(k);
    case TRAINS: return trains_key(k, now);
    case KEY: return key_key(k);
    case TYPING: return type_key(k, now);
    case READING:
        if (k != HS_BACK && k != HS_LEFT_SOFT) return APP_IGNORED;
        media_close();
        page = KEY;
        return APP_DRAW;
    }
    return APP_IGNORED;
}

static void draw(int64_t now)
{
    if (page == READING) read_draw();
    if (page == WAY) way_draw(now);
    else if (page == TRAINS) trains_draw();
    else if (page == KEY) key_draw();
    else if (page == TYPING) type_draw();
}

static int64_t next(int64_t now)
{
    if (page == TYPING) {
        if (ui_editor_tick(&editor, now)) return now;
        int64_t due = ui_editor_due(&editor);
        return due ? due : APP_IDLE;
    }
    if (page == KEY) return APP_IDLE;
    if (asked || page == READING) return now + LOOK_MS;
    int64_t minute = now + MINUTE - wall_clock(now) % MINUTE, due = track_next(now);
    return due > now && due < minute ? due : minute;
}

static bool typing(void) { return page == TYPING && ui_editor_holds(&editor); }

static void closed(void)
{
    if (asked == BOARD) find_trains(""), asked = NOTHING;
    choosing = false;
    seen = (struct trip){0};
}

const struct app journey_app = {
    .name = N_("Journey"), .open = open, .close = closed, .key = pressed, .draw = draw, .next = next, .typing = typing, .show = show
};
