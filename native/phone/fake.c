#define _POSIX_C_SOURCE 200809L
#include "fake.h"
#include "platform.h"
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PEOPLE = 200, TEXTS = 200, CALLS = 100, EVENTS = 8, NEVER_MS = 1 << 30 };
enum { RING_AFTER = 900, ANSWER_AFTER = 2600, LINGER = 2000, MISSED_AFTER = 30000, SENT_AFTER = 900, DELIVERED_AFTER = 2200,
       REPLY_AFTER = 5000 };

struct text { int64_t id, when, at; enum sms_state state; bool unread, draft; char number[PHONE_NUMBER], *text; };
struct live { struct phone_call call; int64_t from; bool outgoing, answered; };
static struct {
    bool on, changed;
    struct phone_status status;
    struct phone_apn apn;
    struct phone_time time;
    int64_t time_at;
    int commands;
    struct phone_audio audio;
    char tones[16];
    struct contact people[PEOPLE];
    struct text texts[TEXTS]; // Oldest first
    struct call_record log[CALLS]; // Newest first
    struct live calls[PHONE_CALLS];
    struct phone_event events[EVENTS];
    int people_count, text_count, log_count, call_count, event_count;
    int64_t id, now, reply_at;
    char reply_to[PHONE_NUMBER];
} f = { .status = { .modem = -1, .sim = -1, .registration = -1, .signal = -1, .tries = -1, .data = -1, .country = -1 } };

static void copy(char *out, int size, const char *in) { snprintf(out, (size_t)size, "%s", in); }

// Status

void phone_status(struct phone_status *out) { *out = f.status; }
static void settle(void)
{
    bool ready = f.status.radio && f.status.sim == PHONE_SIM_READY;
    f.status.modem = !f.on ? -1 : f.status.sim == PHONE_SIM_LOCKED || f.status.sim == PHONE_SIM_BLOCKED ? PHONE_MODEM_LOCKED :
                     f.status.radio ? PHONE_MODEM_ENABLED : PHONE_MODEM_DISABLED;
    f.status.registration = ready ? 1 : -1;
    f.status.signal = ready ? 80 : -1;
    f.status.country = ready ? 234 : -1;
    copy(f.status.operator_name, sizeof f.status.operator_name, ready ? "Example" : "");
    f.changed = true;
}
void phone_radio(bool on) { f.status.radio = on; ++f.commands; settle(); }
void phone_data(bool on) { f.status.data = on ? PHONE_DATA_ON : PHONE_DATA_OFF; ++f.commands; f.changed = true; }
bool phone_apn(struct phone_apn *out) { *out = f.apn; return true; }
void phone_apn_save(const struct phone_apn *apn) { f.apn = *apn; ++f.commands; f.changed = true; }
int fake_phone_commands(void) { return f.commands; }
bool phone_time(struct phone_time *out)
{
    int64_t age = f.now - f.time_at;
    *out = (struct phone_time){ .wall = f.time.wall + age, .age = age, .offset = f.time.offset };
    return f.time.wall != 0;
}
void fake_phone_time(int country, int64_t wall, int offset)
{
    f.status.country = country;
    f.time = (struct phone_time){ .wall = wall, .offset = offset };
    f.time_at = f.now;
    f.changed = true;
}

static bool attempt(bool right, enum phone_sim_state wrong, int tries)
{
    if (right) {
        f.status.sim = PHONE_SIM_READY;
        f.status.tries = 3;
    } else if (--f.status.tries <= 0) {
        f.status.sim = wrong;
        f.status.tries = tries;
    }
    settle();
    return right;
}
void phone_unlock(const char *pin)
{
    if (f.status.sim == PHONE_SIM_LOCKED) attempt(!strcmp(pin, "1234"), PHONE_SIM_BLOCKED, 10);
}
void phone_unblock(const char *puk, const char *pin)
{
    (void)pin;
    if (f.status.sim == PHONE_SIM_BLOCKED) attempt(!strcmp(puk, "12345678"), PHONE_SIM_ABSENT, -1);
}
void fake_phone_sim(enum phone_sim_state sim)
{
    f.status.sim = sim;
    f.status.tries = sim == PHONE_SIM_BLOCKED ? 10 : 3;
    settle();
}
void fake_phone_signal(int percent)
{
    f.status.signal = percent;
    f.status.registration = percent < 0 ? 2 : 1;
    f.changed = true;
}

// People

static int by_name(const void *a, const void *b)
{
    return phone_name_order(((const struct contact *)a)->name, ((const struct contact *)b)->name);
}
void phone_contact_save(const struct contact *contact)
{
    int i = 0;
    while (i < f.people_count && f.people[i].id != contact->id) ++i;
    if (i == PEOPLE) return;
    f.people[i] = *contact;
    if (i == f.people_count) {
        ++f.people_count;
        f.people[i].id = ++f.id;
    }
    qsort(f.people, (size_t)f.people_count, sizeof *f.people, by_name);
    f.changed = true;
}
void phone_contact_delete(int64_t id)
{
    for (int i = 0; i < f.people_count; ++i)
        if (f.people[i].id == id) f.people[i] = f.people[--f.people_count];
    qsort(f.people, (size_t)f.people_count, sizeof *f.people, by_name);
    f.changed = true;
}
int phone_contacts(const char *filter, int first, struct contact *out, int max)
{
    int n = 0;
    for (int i = 0; i < f.people_count && n < max; ++i) {
        if (filter && *filter && !phone_matches(filter, f.people[i].name, f.people[i].number)) continue;
        if (first-- <= 0) out[n++] = f.people[i];
    }
    return n;
}
int phone_contact_count(const char *filter)
{
    int n = 0;
    for (int i = 0; i < f.people_count; ++i)
        n += !filter || !*filter || phone_matches(filter, f.people[i].name, f.people[i].number);
    return n;
}
bool phone_contact(int64_t id, struct contact *out)
{
    for (int i = 0; i < f.people_count; ++i)
        if (f.people[i].id == id) return *out = f.people[i], true;
    return false;
}
bool phone_name(const char *number, char out[PHONE_NAME])
{
    for (int i = 0; *number && i < f.people_count; ++i)
        if (phone_same_number(f.people[i].number, number)) return strcpy(out, f.people[i].name), true;
    return false;
}

static void tell(int kind, const char *number, const char *text)
{
    if (f.event_count == EVENTS) memmove(f.events, f.events + 1, --f.event_count * sizeof *f.events);
    struct phone_event *e = &f.events[f.event_count++];
    *e = (struct phone_event){ .kind = kind };
    copy(e->number, sizeof e->number, number);
    copy(e->text, sizeof e->text, text);
    phone_name(number, e->name);
    f.changed = true;
}
bool phone_event(struct phone_event *out)
{
    if (!f.event_count) return false;
    *out = f.events[0];
    memmove(f.events, f.events + 1, --f.event_count * sizeof *f.events);
    return true;
}

// Calls

static void record(const char *number, enum record_kind kind, int64_t when, int seconds)
{
    if (f.log_count == CALLS) --f.log_count;
    memmove(f.log + 1, f.log, f.log_count++ * sizeof *f.log);
    f.log[0] = (struct call_record){ .id = ++f.id, .when = when, .kind = kind, .seconds = seconds,
                                     .seen = kind != RECORD_MISSED };
    copy(f.log[0].number, PHONE_NUMBER, number);
    f.changed = true;
}
static struct live *call_by(unsigned id)
{
    for (int i = 0; i < f.call_count; ++i)
        if (f.calls[i].call.id == id && f.calls[i].call.state != CALL_ENDED) return &f.calls[i];
    return NULL;
}
static void finish(struct live *c, enum call_end end, bool mine)
{
    if (c->call.state == CALL_ENDED) return;
    enum record_kind kind = c->outgoing ? RECORD_OUT : c->answered ? RECORD_IN : mine ? RECORD_DECLINED : RECORD_MISSED;
    record(c->call.number, kind, wall_clock(f.now), c->answered ? (int)((f.now - c->call.since) / 1000) : 0);
    if (kind == RECORD_MISSED) tell(PHONE_CALL_MISSED, c->call.number, "");
    c->call.state = CALL_ENDED;
    c->call.end = end;
    c->from = f.now;
    f.changed = true;
}
static struct live *add(const char *number, enum call_state state)
{
    if (f.call_count == PHONE_CALLS) return NULL;
    struct live *c = &f.calls[f.call_count++];
    *c = (struct live){ .call = { .id = (unsigned)++f.id, .state = state }, .from = f.now, .outgoing = state == CALL_DIALLING };
    copy(c->call.number, PHONE_NUMBER, number);
    phone_name(number, c->call.name);
    if (f.call_count == 1) {
        f.audio = (struct phone_audio){0};
        *f.tones = 0;
    }
    f.changed = true;
    return c;
}
bool phone_emergency(const char *number)
{
    return !strcmp(number, "112") || !strcmp(number, "911") || !strcmp(number, "999");
}
bool phone_dial(const char *number)
{
    char clean[PHONE_NUMBER];
    if (!f.on || !phone_dialable(number, clean)) return false;
    if (!phone_emergency(clean) && f.status.registration != 1) return false;
    for (int i = 0; i < f.call_count; ++i)
        if (f.calls[i].call.state == CALL_ACTIVE) f.calls[i].call.state = CALL_HELD;
    return add(clean, CALL_DIALLING) != NULL;
}
void fake_phone_ring(const char *number) { add(number, f.call_count ? CALL_WAITING : CALL_INCOMING); }
void fake_phone_remote_end(enum call_end end)
{
    for (int i = 0; i < f.call_count; ++i) finish(&f.calls[i], end, false);
}
static void answered(struct live *c)
{
    c->call.state = CALL_ACTIVE;
    c->call.since = f.now;
    c->answered = f.changed = true;
}
void phone_answer(unsigned id)
{
    struct live *c = call_by(id);
    if (!c) return;
    for (int i = 0; i < f.call_count; ++i)
        if (f.calls[i].call.state == CALL_ACTIVE) f.calls[i].call.state = CALL_HELD;
    answered(c);
}
void phone_hang_up(unsigned id)
{
    for (int i = 0; i < f.call_count; ++i)
        if (!id || f.calls[i].call.id == id) finish(&f.calls[i], CALL_END_NORMAL, true);
}
void phone_swap(void)
{
    for (int i = 0; i < f.call_count; ++i) {
        enum call_state *state = &f.calls[i].call.state;
        *state = *state == CALL_ACTIVE ? CALL_HELD : *state == CALL_HELD ? CALL_ACTIVE : *state;
    }
    f.changed = true;
}
void phone_tone(char key)
{
    size_t n = strlen(f.tones);
    if (n < sizeof f.tones - 1) memcpy(f.tones + n, (char[]){key, 0}, 2);
}
const char *fake_phone_tones(void) { return f.tones; }
void phone_mute(bool on) { f.audio.muted = on; f.changed = true; }
void fake_phone_route(enum phone_route route) { f.audio.route = route; f.changed = true; }
void phone_speaker(bool on) { f.audio.route = on ? ROUTE_SPEAKER : ROUTE_EARPIECE; f.changed = true; }
struct phone_audio phone_audio(void) { return f.audio; }
int phone_calls(struct phone_call out[PHONE_CALLS])
{
    static const int order[] = { [CALL_DIALLING] = 1, [CALL_ALERTING] = 1, [CALL_ACTIVE] = 1, [CALL_HELD] = 2, [CALL_ENDED] = 3 };
    int n = 0;
    for (int rank = 0; rank < 4; ++rank)
        for (int i = 0; i < f.call_count; ++i)
            if (order[f.calls[i].call.state] == rank) out[n++] = f.calls[i].call;
    return n;
}

// Texts

int fake_phone_reads;
// A sender without a number only matches itself, as in the phone's records.
static bool same(const char *a, const char *b) { return !strcmp(a, b) || phone_same_number(a, b); }
static struct text *store(const char *number, const char *text, enum sms_state state, int64_t when)
{
    if (f.text_count == TEXTS) {
        free(f.texts[0].text);
        memmove(f.texts, f.texts + 1, --f.text_count * sizeof *f.texts);
    }
    struct text *t = &f.texts[f.text_count++];
    *t = (struct text){ .id = ++f.id, .when = when, .at = f.now, .state = state, .text = strdup(text) };
    copy(t->number, PHONE_NUMBER, number);
    f.changed = true;
    return t;
}
static void forget(int i)
{
    free(f.texts[i].text);
    memmove(f.texts + i, f.texts + i + 1, (size_t)(--f.text_count - i) * sizeof *f.texts);
    f.changed = true;
}
void fake_phone_text(const char *number, const char *text)
{
    store(number, text, SMS_RECEIVED, wall_clock(f.now))->unread = true;
    tell(PHONE_SMS_ARRIVED, number, text);
}
bool phone_sms_send(const char *number, const char *text)
{
    char clean[PHONE_NUMBER];
    if (!*text || strlen(text) >= PHONE_TEXT || !phone_dialable(number, clean) || f.status.registration != 1) return false;
    phone_draft_save(clean, "");
    store(clean, text, SMS_SENDING, wall_clock(f.now));
    return true;
}
void phone_sms_retry(int64_t id)
{
    for (int i = 0; i < f.text_count; ++i)
        if (f.texts[i].id == id && f.texts[i].state == SMS_FAILED) {
            f.texts[i].state = SMS_SENDING;
            f.texts[i].at = f.now;
            f.changed = true;
        }
}
void phone_sms_delete(int64_t id)
{
    for (int i = f.text_count; i--;) if (f.texts[i].id == id) forget(i);
}
int phone_sms_count(const char *number)
{
    int n = 0;
    for (int i = 0; i < f.text_count; ++i) n += !f.texts[i].draft && same(f.texts[i].number, number);
    return n;
}
bool phone_sms(const char *number, int back, struct sms *out)
{
    ++fake_phone_reads;
    for (int i = f.text_count; i--;) {
        struct text *t = &f.texts[i];
        if (t->draft || !same(t->number, number) || back--) continue;
        *out = (struct sms){ .id = t->id, .when = t->when, .state = t->state };
        copy(out->text, sizeof out->text, t->text);
        return true;
    }
    return false;
}
void phone_draft(const char *number, char out[PHONE_TEXT])
{
    *out = 0;
    for (int i = 0; i < f.text_count; ++i)
        if (f.texts[i].draft && same(f.texts[i].number, number)) copy(out, PHONE_TEXT, f.texts[i].text);
}
void phone_draft_save(const char *number, const char *text)
{
    for (int i = f.text_count; i--;)
        if (f.texts[i].draft && same(f.texts[i].number, number)) forget(i);
    if (*text) store(number, text, SMS_SENDING, wall_clock(f.now))->draft = true;
}
static int conversations(struct conversation *all)
{
    int n = 0;
    for (int i = f.text_count; i--;) {
        struct text *t = &f.texts[i];
        int k = 0;
        while (k < n && !same(all[k].number, t->number)) ++k;
        if (k == n) {
            all[n] = (struct conversation){ .when = t->when, .draft = t->draft, .mine = t->state != SMS_RECEIVED,
                                            .failed = t->state == SMS_FAILED };
            copy(all[n].number, PHONE_NUMBER, t->number);
            copy(all[n].text, sizeof all[n].text, t->text);
            phone_name(t->number, all[n++].name);
        }
        all[k].unread += t->unread;
    }
    return n;
}
static struct conversation threads[TEXTS];
int phone_conversation_count(void) { return conversations(threads); }
int phone_conversations(int first, struct conversation *out, int max)
{
    int n = conversations(threads) - first;
    if (n > max) n = max;
    if (n > 0) memcpy(out, threads + first, (size_t)n * sizeof *out);
    return n > 0 ? n : 0;
}
void phone_conversation_read(const char *number)
{
    for (int i = 0; i < f.text_count; ++i)
        if (f.texts[i].unread && same(f.texts[i].number, number)) f.texts[i].unread = false, f.changed = true;
}
void phone_conversation_delete(const char *number)
{
    for (int i = f.text_count; i--;) if (same(f.texts[i].number, number)) forget(i);
}
int phone_unread(void)
{
    int n = 0;
    for (int i = 0; i < f.text_count; ++i) n += f.texts[i].unread;
    return n;
}

// Call history

int phone_record_count(void) { return f.log_count; }
int phone_records(int first, struct call_record *out, int max)
{
    int n = f.log_count - first;
    if (n > max) n = max;
    for (int i = 0; i < n; ++i) {
        out[i] = f.log[first + i];
        phone_name(out[i].number, out[i].name);
    }
    return n > 0 ? n : 0;
}
void phone_records_seen(int64_t id)
{
    const char *from = NULL;
    for (int i = 0; i < f.log_count; ++i) if (f.log[i].id == id) from = f.log[i].number;
    for (int i = 0; i < f.log_count; ++i)
        if (!f.log[i].seen && (!id || (from && f.log[i].id <= id && !strcmp(from, f.log[i].number))))
            f.log[i].seen = f.changed = true;
}
void phone_record_delete(int64_t id)
{
    int kept = 0;
    for (int i = 0; i < f.log_count; ++i) if (id && f.log[i].id != id) f.log[kept++] = f.log[i];
    f.log_count = kept;
    f.changed = true;
}
int phone_missed(void)
{
    int n = 0;
    for (int i = 0; i < f.log_count; ++i) n += !f.log[i].seen;
    return n;
}

// Time. Each step takes as long as it would with somebody at the other end.

static int64_t due(const struct live *c)
{
    switch (c->call.state) {
    case CALL_DIALLING: return c->from + RING_AFTER;
    case CALL_ALERTING: return c->from + ANSWER_AFTER;
    case CALL_INCOMING: case CALL_WAITING: return c->from + MISSED_AFTER;
    case CALL_ENDED: return c->from + LINGER;
    default: return INT64_MAX;
    }
}
static int64_t text_due(const struct text *t)
{
    return t->draft ? INT64_MAX : t->state == SMS_SENDING ? t->at + SENT_AFTER : t->state == SMS_SENT && t->at ? t->at + DELIVERED_AFTER : INT64_MAX;
}

bool phone_update(int64_t now)
{
    f.now = now;
    for (int i = f.call_count; i--;) {
        struct live *c = &f.calls[i];
        if (now < due(c)) continue;
        f.changed = true;
        if (c->call.state == CALL_DIALLING) c->call.state = CALL_ALERTING;
        else if (c->call.state == CALL_ALERTING) answered(c);
        else if (c->call.state == CALL_ENDED) memmove(c, c + 1, (size_t)(--f.call_count - i) * sizeof *c);
        else finish(c, CALL_END_NORMAL, false);
    }
    for (int i = 0; i < f.text_count; ++i) {
        struct text *t = &f.texts[i];
        if (now < text_due(t)) continue;
        bool lost = t->state == SMS_SENDING && same(t->number, FAKE_PHONE_LOST);
        t->state = lost ? SMS_FAILED : t->state == SMS_SENDING ? SMS_SENT : SMS_DELIVERED;
        f.changed = true;
        if (lost) tell(PHONE_SMS_NOT_SENT, t->number, t->text);
        if (t->state != SMS_DELIVERED) continue;
        f.reply_at = now + REPLY_AFTER;
        strcpy(f.reply_to, t->number);
    }
    if (f.reply_at && now >= f.reply_at) {
        f.reply_at = 0;
        fake_phone_text(f.reply_to, "Sounds good, see you then.");
    }
    bool changed = f.changed;
    f.changed = false;
    return changed;
}
int phone_wait(struct pollfd *peer, int timeout, int64_t now)
{
    *peer = (struct pollfd){ .fd = -1 };
    int64_t next = f.changed ? now : f.reply_at ? f.reply_at : INT64_MAX;
    for (int i = 0; i < f.call_count; ++i) if (due(&f.calls[i]) < next) next = due(&f.calls[i]);
    for (int i = 0; i < f.text_count; ++i) if (text_due(&f.texts[i]) < next) next = text_due(&f.texts[i]);
    if (next == INT64_MAX) return timeout;
    int64_t left = next > now ? next - now : 0;
    if (left > NEVER_MS) left = NEVER_MS;
    return timeout < 0 || left < timeout ? (int)left : timeout;
}
void phone_open(void) {}
void phone_close(void) {}

void fake_phone_start(int64_t now)
{
    // Numbers that the UK regulator keeps free for films and examples.
    static const struct { const char *name, *number; } people[] = {
        { "Alex Morgan", "07700 900142" }, { "Jamie Chen", "07700 900317" }, { "Riley Park", "07700 900468" },
        { "Mum", "020 7946 0112" }, { "Sam Okafor", "07700 900555" }, { "Dentist", "020 7946 0871" },
        { "Élodie Martin", "07700 900623" }, { "Work", "020 7946 0300" }, { "Taxi", "020 7946 0999" }
    };
    for (int i = 0; i < f.text_count; ++i) free(f.texts[i].text);
    memset(&f, 0, sizeof f);
    f.on = f.status.known = f.status.radio = true;
    f.now = now;
    fake_phone_sim(PHONE_SIM_READY);
    f.status.data = PHONE_DATA_ON;
    for (size_t i = 0; i < sizeof people / sizeof *people; ++i) {
        struct contact c = {0};
        copy(c.name, PHONE_NAME, people[i].name);
        copy(c.number, PHONE_NUMBER, people[i].number);
        phone_contact_save(&c);
    }
    int64_t wall = wall_clock(now), minute = 60000, hour = 60*minute, day = 24*hour;
    static const struct { const char *number, *text; int minutes; enum sms_state state; } texts[] = {
        { "020 7946 0871", "Reminder: your check-up is on Tuesday at 10:40. Reply STOP to opt out.", 2*1440, SMS_RECEIVED },
        { "07700 900468", "Thanks for the lift!", 1500, SMS_RECEIVED },
        { "07700 900468", "Any time.", 1490, SMS_DELIVERED },
        { "020 7946 0112", "Call me when you're home x", 190, SMS_RECEIVED },
        { "Parcel", "Your parcel comes today between 17:10 and 18:10. Follow it at https://example.com/track/8842", 131, SMS_RECEIVED },
        { "07700 900317", "Are you free later?", 62, SMS_RECEIVED },
        { "07700 900317", "After six. Shall we try the new place by the station?", 55, SMS_DELIVERED },
        { "07700 900317", "Perfect. I'll book a table for half past.", 51, SMS_RECEIVED },
        { "07700 900142", "On my way. See you at six.", 4, SMS_RECEIVED }
    };
    for (size_t i = 0; i < sizeof texts / sizeof *texts; ++i)
        store(texts[i].number, texts[i].text, texts[i].state, wall - texts[i].minutes*minute);
    f.texts[f.text_count-1].unread = true;
    record("020 7946 0300", RECORD_IN, wall - 3*day, 312);
    record("07700 900555", RECORD_DECLINED, wall - 2*day, 0);
    record("07700 900468", RECORD_OUT, wall - day, 0);
    record("020 7946 0112", RECORD_IN, wall - 26*hour, 1264);
    record("07700 900888", RECORD_MISSED, wall - 5*hour, 0);
    f.log[0].seen = true;
    record("07700 900317", RECORD_OUT, wall - 2*hour, 95);
    record("07700 900142", RECORD_MISSED, wall - 21*minute, 0);
}
