// Calls. ModemManager makes an object for each one. A call is written down when
// it begins, so a restart finds it again and a crash can't lose it.
#include "service.h"
#include <stdio.h>

enum { MM_UNKNOWN, MM_DIALING, MM_RINGING_OUT, MM_RINGING_IN, MM_ACTIVE, MM_HELD, MM_WAITING, MM_TERMINATED };
enum { REASON_BUSY = 5, REASON_ERROR, REASON_AUDIO }; // MMCallStateReason
enum { OUTGOING = 2 };                                // MMCallDirection
enum { PLACES = RECORDS_OPEN };

#define EACH(s, c) struct call *c = (s)->calls; c < (s)->calls + PLACES; ++c

static struct call *find(struct service *s, unsigned id)
{
    for (EACH(s, c)) if (id && c->id == id && !c->extra) return c;
    return NULL;
}

static struct call *at(struct service *s, const char *path)
{
    for (EACH(s, c)) if (c->id && !strcmp(c->path, path)) return c;
    return NULL;
}

static struct call *in_state(struct service *s, enum call_state state)
{
    for (EACH(s, c)) if (c->id && !c->extra && c->state == state) return c;
    return NULL;
}

static int others(struct service *s, const struct call *except)
{
    int n = 0;
    for (EACH(s, c)) n += c->id && c != except && !c->extra;
    return n;
}

bool calls_busy(const struct service *s)
{
    for (int i = 0; i < PLACES; ++i) if (s->calls[i].id) return true;
    return false;
}

static int append(sd_bus_message *m, const struct service *s)
{
    int r = sd_bus_message_open_container(m, 'a', "(uiixs)");
    for (const struct call *c = s->calls; r >= 0 && c < s->calls + PLACES; ++c)
        if (c->id && !c->extra) r = sd_bus_message_append(m, "(uiixs)", c->id, c->state, c->end, c->since, c->number);
    if (r >= 0) r = sd_bus_message_close_container(m);
    return r < 0 ? r : sd_bus_message_append(m, "ib", s->route, s->muted);
}

int calls_get(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    return answer(m, data, append);
}

static void publish(struct service *s) { announce(s, "CallsChanged", append); }

// From the first moment the modem has the call, not while it's still waking up.
// An incoming one gets sound once it's answered. The shell rings until then.
const char *calls_audio(const struct service *s)
{
    static const char *const names[] = {
        [ROUTE_EARPIECE] = "earpiece", [ROUTE_SPEAKER] = "speaker",
        [ROUTE_HEADSET] = "headset", [ROUTE_BLUETOOTH] = "bluetooth"
    };
    for (const struct call *c = s->calls; c < s->calls + PLACES; ++c)
        if (c->id && *c->path && !c->extra &&
            (c->answering || (c->state != CALL_INCOMING && c->state != CALL_WAITING))) return names[s->route];
    return "off";
}

static void drop(struct call *c)
{
    sd_bus_slot_unref(c->asked);
    *c = (struct call){0};
}

static struct call *take(struct service *s, enum call_state state, enum record_kind kind)
{
    for (EACH(s, c)) {
        if (c->id) continue;
        if (!++s->last_call) ++s->last_call;
        *c = (struct call){.s = s, .id = s->last_call, .state = state, .kind = kind, .tried = -1};
        return c;
    }
    return NULL;
}

// Calls that were open when the service stopped and are gone now. Nobody saw
// them end, so their length stays 0.
static void sweep(struct service *s)
{
    int64_t open[PLACES];
    for (int i = 0; i < PLACES; ++i) {
        if (s->calls[i].id && !s->calls[i].known) return;
        open[i] = s->calls[i].record;
    }
    if (records_calls_close(&s->records, open)) records_changed(s, RECORDS_LOG);
}

// Ends here for good: the log, the shell, the modem's list, and then the place.
static void finish(struct call *c, enum call_end end)
{
    struct service *s = c->s;
    int seconds = c->since ? (now_ms() - c->since) / 1000 : 0;
    if (records_call_end(&s->records, c->record, c->kind, seconds)) records_changed(s, RECORDS_LOG);
    c->state = CALL_ENDED;
    c->end = end;
    bool last = !others(s, c);
    if (last && s->muted) device_mute(s, false);
    if (last) {
        s->muted = false;
        s->route = ROUTE_EARPIECE;
        s->tone = sd_bus_slot_unref(s->tone);
        *s->tones = 0;
    }
    if (!c->extra) publish(s);
    if (c->kind == RECORD_MISSED) event(s, PHONE_CALL_MISSED, c->number, "");
    if (*c->path) ask(s, NULL, s->modem, VOICE, "DeleteCall", NULL, NULL, 0, "o", c->path);
    drop(c);
}

static int hung_up(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)m, (void)error;
    struct call *c = data;
    c->asked = sd_bus_slot_unref(c->asked);
    return 0;
}

static void hang_up(struct call *c)
{
    if (!c->extra && (c->state == CALL_INCOMING || c->state == CALL_WAITING)) c->kind = RECORD_DECLINED;
    c->ending = true;
    if (!*c->path && !c->asked) finish(c, CALL_END_NORMAL);
    // While a start or an answer is open the modem has no number for the call.
    // ModemManager would forget it then, and it would ring on. See to it later.
    else if (!c->asked) ask(c->s, &c->asked, c->path, CALL, "Hangup", hung_up, c, 10, "");
}

void calls_end(struct service *s)
{
    for (EACH(s, c)) if (c->id && !c->ending) hang_up(c);
}

void calls_lost(struct service *s)
{
    s->listing = sd_bus_slot_unref(s->listing);
    // An emergency call may still be waiting for this very modem to start.
    for (EACH(s, c)) {
        if (c->id && !c->known) drop(c);
        else if (c->id && (*c->path || c->asked)) finish(c, CALL_END_ERROR);
    }
}

// Outgoing calls

// Without a network, ModemManager lets only some numbers through: 112, 911,
// what the SIM lists, and more without a SIM. Every GSM network takes 112 as an
// emergency call, so it stands in for 999 when that would be turned down.
static const char *to_dial(const struct call *c)
{
    const struct service *s = c->s;
    char number[PHONE_NUMBER + 2];
    snprintf(number, sizeof number, " %s ", c->number);
    bool allowed = !c->emergency || registered(s) || s->current.sim == PHONE_SIM_ABSENT ||
                   strstr(" 112 911 ", number) || strstr(s->sim_emergency, number);
    return allowed ? c->number : "112";
}

static enum call_end no_answer(const struct service *s)
{
    return registered(s) ? CALL_END_ERROR : CALL_END_NO_SERVICE;
}

static int started(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct call *c = data;
    c->asked = sd_bus_slot_unref(c->asked);
    c->starting = false;
    bool busy = c->end == CALL_END_BUSY || c->end == CALL_END_REFUSED;
    if (failed(m)) finish(c, busy ? c->end : no_answer(c->s));
    else if (c->over) finish(c, c->end);
    else if (c->ending) hang_up(c);
    return 0;
}

static int created(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct call *c = data;
    struct service *s = c->s;
    const char *path;
    c->asked = sd_bus_slot_unref(c->asked);
    if (failed(m)) {
        // A modem that only just appeared may not take calls yet. The signal
        // that it does brings us back here.
        bool early = c->emergency && !c->ending && calls_deadline(s) > 0 &&
                     (sd_bus_message_is_method_error(m, SD_BUS_ERROR_UNKNOWN_METHOD) ||
                      sd_bus_message_is_method_error(m, SD_BUS_ERROR_UNKNOWN_INTERFACE) ||
                      sd_bus_message_is_method_error(m, SD_BUS_ERROR_UNKNOWN_OBJECT));
        if (early) c->tried = s->rounds;
        else finish(c, no_answer(s));
        return 0;
    }
    if (sd_bus_message_read(m, "o", &path) <= 0 || strlen(path) >= sizeof c->path) {
        finish(c, CALL_END_ERROR);
        return 0;
    }
    // Its signal came first and looked like somebody else's call.
    struct call *twin = at(s, path);
    if (twin) drop(twin);
    strcpy(c->path, path);
    records_call_path(&s->records, c->record, path);
    c->starting = !c->ending && ask(s, &c->asked, c->path, CALL, "Start", started, c, 95, "") >= 0;
    if (!c->starting) finish(c, CALL_END_NORMAL);
    return 0;
}

static void create(struct call *c)
{
    if (ask(c->s, &c->asked, c->s->modem, VOICE, "CreateCall", created, c, 10,
            "a{sv}", 1, "number", "s", to_dial(c)) < 0) finish(c, CALL_END_NO_SERVICE);
}

static int held(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct call *c = data;
    c->asked = sd_bus_slot_unref(c->asked);
    if (c->ending) finish(c, CALL_END_NORMAL);
    else if (failed(m)) finish(c, CALL_END_ERROR);
    else create(c);
    return 0;
}

static void place(struct call *c)
{
    struct service *s = c->s;
    int modem = s->current.modem;
    bool low = s->current.power == POWER_LOW || s->current.power == POWER_OFF;
    bool ready = modem == PHONE_MODEM_ENABLED ||
        (c->emergency && (modem == PHONE_MODEM_LOCKED || (modem == PHONE_MODEM_FAILED && !low)));
    if (!ready && !c->emergency) {
        finish(c, CALL_END_NO_SERVICE);
        return;
    }
    if (c->emergency && calls_deadline(s) > 0) {
        // It waits for the modem to start, and for other calls to end. When
        // time is up it's tried with everything as it is.
        for (EACH(s, other)) if (other->id && other != c && !other->ending) hang_up(other);
        if (!ready || others(s, c) || c->tried == s->rounds) return;
    }
    if (c->emergency || !in_state(s, CALL_ACTIVE)) create(c);
    else if (ask(s, &c->asked, s->modem, VOICE, "HoldAndAccept", held, c, 10, "") < 0) finish(c, CALL_END_ERROR);
}

void calls_next(struct service *s)
{
    for (EACH(s, c)) if (c->id && !*c->path && !c->asked) place(c);
}

int64_t calls_deadline(const struct service *s)
{
    for (const struct call *c = s->calls; c < s->calls + PLACES; ++c)
        if (c->id && c->emergency && !*c->path && !c->asked) return s->give_up - now_ms();
    return INT64_MAX;
}

int call_dial(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    const char *text;
    char number[PHONE_NUMBER], word[PHONE_NUMBER + 2];
    int r = sd_bus_message_read(m, "s", &text);
    if (r < 0) return r;
    if (!phone_dialable(text, number)) return refuse(error, INVALID);
    snprintf(word, sizeof word, " %s ", number);
    bool emergency = strstr(s->emergency, word);
    if (!s->radio && !emergency) return refuse(error, PHONE_ERROR_OFF);
    // One that isn't up yet, or a second one, leaves no room. In an emergency
    // the others are ended.
    for (EACH(s, c)) {
        bool settled = (c->state == CALL_ACTIVE || c->state == CALL_HELD) && !others(s, c);
        if (c->id && !c->extra && (c->emergency || (!emergency && !settled))) return refuse(error, PHONE_ERROR_BUSY);
    }
    struct call *c = take(s, CALL_DIALLING, RECORD_OUT);
    if (!c) return refuse(error, PHONE_ERROR_BUSY);
    strcpy(c->number, number);
    c->emergency = emergency;
    c->known = true;
    c->record = records_call_begin(&s->records, number, RECORD_OUT, wall_ms());
    publish(s);
    if (emergency) {
        s->give_up = now_ms() + (*s->modem ? 15000 : 60000);
        device_land(s);
        if (!s->radio || !*s->modem) radio_set(s, true);
    }
    return done(m, 0);
}

// Calls the modem tells about

// Incoming calls have a record from their first state on.
static void update(struct call *c, int state, unsigned reason)
{
    static const enum call_state states[] = {
        [MM_DIALING] = CALL_DIALLING, [MM_RINGING_OUT] = CALL_ALERTING, [MM_RINGING_IN] = CALL_INCOMING,
        [MM_ACTIVE] = CALL_ACTIVE, [MM_HELD] = CALL_HELD, [MM_WAITING] = CALL_WAITING
    };
    struct service *s = c->s;
    if (state == MM_TERMINATED) {
        // One reason stands for both. A line that's busy never rings.
        c->end = reason == REASON_BUSY ? c->state == CALL_ALERTING ? CALL_END_REFUSED : CALL_END_BUSY :
                 reason == REASON_ERROR || reason == REASON_AUDIO ? CALL_END_ERROR : CALL_END_NORMAL;
        if (c->starting) c->over = true; // The reply to Start says more.
        else finish(c, c->end);
        return;
    }
    if (state <= MM_UNKNOWN || state > MM_TERMINATED) return;
    c->state = states[state];
    if (state == MM_ACTIVE) c->answering = false;
    if (state == MM_ACTIVE && !c->since) {
        c->since = now_ms();
        if (c->kind != RECORD_OUT) c->kind = RECORD_IN;
        records_call_answered(&s->records, c->record, c->kind, c->since);
    }
    if (!c->extra) publish(s);
}

static void adopt(struct call *c, int direction, const char *number)
{
    struct service *s = c->s;
    struct records_call open;
    bool outgoing = direction == OUTGOING;
    snprintf(c->number, sizeof c->number, "%s", number);
    c->kind = outgoing ? RECORD_OUT : RECORD_MISSED;
    if (records_call_find(&s->records, c->path, &open) && (open.kind == RECORD_OUT) == outgoing) {
        c->record = open.id;
        c->since = open.since;
        c->kind = open.kind;
        strcpy(c->number, open.number); // As the owner dialled it.
        return;
    }
    c->record = records_call_begin(&s->records, c->number, c->kind, wall_ms());
    records_call_path(&s->records, c->record, c->path);
}

static int seen(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct call *c = data;
    struct service *s = c->s;
    const char *number = "";
    int state = MM_UNKNOWN, direction = 0, reason = 0;
    const struct field fields[] = {
        {"State", "i", &state}, {"StateReason", "i", &reason}, {"Direction", "i", &direction},
        {"Number", "s", &number}, {0}
    };
    c->asked = sd_bus_slot_unref(c->asked);
    bool ok = !failed(m) && read_fields(m, fields) >= 0;
    if (!ok || (state == MM_UNKNOWN && direction != OUTGOING)) drop(c);
    else {
        adopt(c, direction, number);
        c->known = true;
        // Made before a restart but never started. Don't dial it by surprise.
        if (state == MM_UNKNOWN) finish(c, CALL_END_ERROR);
        else if (state == MM_TERMINATED) update(c, state, reason);
        else {
            // Three calls are more than the screens or a keypad can handle.
            c->extra = direction != OUTGOING && !c->since && others(s, c) >= PHONE_CALLS;
            if (c->extra || c->ending) hang_up(c);
            if (c->id) update(c, state, reason);
        }
    }
    sweep(s);
    return 0;
}

static void look(struct service *s, const char *path)
{
    if (strlen(path) >= sizeof s->calls->path || at(s, path)) return;
    struct call *c = take(s, CALL_INCOMING, RECORD_MISSED);
    if (!c) return;
    c->extra = true; // Until it's known what it is.
    strcpy(c->path, path);
    if (GET_ALL(s, &c->asked, c->path, CALL, seen, c) < 0) drop(c);
}

int call_added(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    const char *path;
    if (sd_bus_message_read(m, "o", &path) > 0) look(data, path);
    return 0;
}

int call_changed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    int before, state;
    unsigned reason;
    struct call *c = at(data, sd_bus_message_get_path(m));
    // While it's first being read, the answer will hold this state too.
    if (c && c->known && sd_bus_message_read(m, "iiu", &before, &state, &reason) > 0) update(c, state, reason);
    return 0;
}

static int listed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct service *s = data;
    const char *path;
    s->listing = sd_bus_slot_unref(s->listing);
    if (!failed(m) && sd_bus_message_enter_container(m, 'v', "ao") > 0 &&
        sd_bus_message_enter_container(m, 'a', "o") > 0)
        while (sd_bus_message_read(m, "o", &path) > 0) look(s, path);
    if (!failed(m)) sweep(s);
    return 0;
}

void calls_scan(struct service *s)
{
    if (!*s->modem) {
        // Without a modem there's no call left to find.
        if (!*s->owner || s->current.modem == PHONE_MODEM_ABSENT) sweep(s);
    } else if (!s->listing) GET(s, &s->listing, s->modem, VOICE, "Calls", listed, s);
}

// What the owner does during a call

static int answered(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct call *c = data;
    c->asked = sd_bus_slot_unref(c->asked);
    // ModemManager ends a ringing call it can't answer. A waiting one goes on.
    if (failed(m)) c->answering = false;
    if (c->ending) hang_up(c);
    return 0;
}

int call_answer(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    unsigned id;
    int r = sd_bus_message_read(m, "u", &id);
    struct call *c = r < 0 ? NULL : find(s, id);
    if (!c || c->asked || (c->state != CALL_INCOMING && c->state != CALL_WAITING)) return refuse(error, INVALID);
    c->answering = true;
    r = c->state == CALL_WAITING ? ask(s, &c->asked, s->modem, VOICE, "HoldAndAccept", answered, c, 10, "")
                                 : ask(s, &c->asked, c->path, CALL, "Accept", answered, c, 10, "");
    return done(m, r);
}

int call_hang_up(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    unsigned id;
    int r = sd_bus_message_read(m, "u", &id);
    if (r < 0) return r;
    struct call *c = find(s, id);
    if (!id) calls_end(s);
    else if (c) hang_up(c);
    else return refuse(error, INVALID);
    return done(m, 0);
}

int call_swap(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    if (!in_state(s, CALL_HELD)) return refuse(error, INVALID);
    int r = ask(s, NULL, s->modem, VOICE, "HoldAndAccept", NULL, NULL, 0, "");
    return done(m, r);
}

// A tone lasts half a second. ModemManager doesn't queue them and the second
// one would be lost, so send each when the one before is done.
static int toned(sd_bus_message *m, void *data, sd_bus_error *error);
static void next_tone(struct service *s)
{
    struct call *c = in_state(s, CALL_ACTIVE);
    char tone[2] = {*s->tones};
    if (!c) *s->tones = 0;
    else if (*tone) ask(s, &s->tone, c->path, CALL, "SendDtmf", toned, s, 10, "s", tone);
}

static int toned(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)m, (void)error;
    struct service *s = data;
    s->tone = sd_bus_slot_unref(s->tone);
    memmove(s->tones, s->tones + 1, strlen(s->tones));
    next_tone(s);
    return 0;
}

int call_tone(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    const char *tone;
    int r = sd_bus_message_read(m, "s", &tone);
    if (r < 0) return r;
    if (strlen(tone) != 1 || !strchr("0123456789*#", *tone) || !in_state(s, CALL_ACTIVE)) return refuse(error, INVALID);
    if (strlen(s->tones) + 1 == sizeof s->tones) return refuse(error, PHONE_ERROR_BUSY);
    strcat(s->tones, tone);
    if (!s->tone) next_tone(s);
    return done(m, 0);
}

int call_mute(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    int on, r = sd_bus_message_read(m, "b", &on);
    if (r < 0) return r;
    if (!calls_busy(s)) return refuse(error, INVALID);
    if (s->muted != on) device_mute(s, on);
    s->muted = on;
    publish(s);
    return done(m, 0);
}

int call_route(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    int route, r = sd_bus_message_read(m, "i", &route);
    if (r < 0) return r;
    if (route < ROUTE_EARPIECE || route > ROUTE_BLUETOOTH || !calls_busy(s)) return refuse(error, INVALID);
    s->route = route;
    publish(s);
    return done(m, 0);
}
