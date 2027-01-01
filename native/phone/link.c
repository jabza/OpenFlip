// The shell's side of phone.h. What changes by the second comes over D-Bus from
// the phone service, the rest from its records, which the shell only reads.
#define _POSIX_C_SOURCE 200809L
#include "bus.h"
#include "records.h"
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <systemd/sd-bus.h>

#define DBUS "org.freedesktop.DBus"
#define BUS_PATH "/org/freedesktop/DBus"
#define EVERYTHING (RECORDS_PEOPLE | RECORDS_TEXTS | RECORDS_LOG)

enum { LINGER = 2000, RECONNECT = 5000, READ_AGAIN = 500, EVENTS = 8 };

static const struct phone_status unknown = {
    .modem = -1, .sim = -1, .registration = -1, .signal = -1, .tries = -1, .data = -1, .country = -1
};

static struct {
    sd_bus *bus;
    sd_bus_slot *asked[4]; // GetStatus, GetDetail, GetCalls and GetTime of a new owner.
    char owner[256];
    int64_t now, retry_at;
    bool failed, more, changed;
    struct phone_status status;
    bool blocked;
    char emergency[128];
    int64_t network_time, network_at; // At that boot time. 0 if unknown.
    int network_offset;

    struct { struct phone_call call; int64_t until; } calls[2 * PHONE_CALLS]; // Until is for ended ones.
    int call_count;
    struct phone_audio audio;
    struct phone_event events[EVENTS];
    int event_count;

    struct records records;
    unsigned stale;        // Tables that couldn't be read, to be tried again then.
    int64_t read_at;
    struct contact *people;
    struct conversation *talks;
    int people_count, talk_count, log_count, missed;
} l = {.status = unknown};

// Records

static int by_name(const void *a, const void *b)
{
    const struct contact *x = a, *y = b;
    int order = phone_name_order(x->name, y->name);
    return order ? order : (x->id > y->id) - (x->id < y->id);
}

static void load(unsigned tables)
{
    unsigned stale = 0;
    void *list;
    int count;
    if (tables & RECORDS_PEOPLE) {
        if ((count = records_contacts(&l.records, (struct contact **)&list)) < 0) stale |= RECORDS_PEOPLE;
        else {
            free(l.people);
            l.people = list;
            l.people_count = count;
            if (count) qsort(l.people, count, sizeof *l.people, by_name);
            tables |= RECORDS_TEXTS; // They show names.
            for (int i = 0; i < l.call_count; ++i) {
                *l.calls[i].call.name = 0;
                phone_name(l.calls[i].call.number, l.calls[i].call.name);
            }
        }
    }
    if (tables & RECORDS_TEXTS) {
        if ((count = records_conversations(&l.records, (struct conversation **)&list)) < 0) stale |= RECORDS_TEXTS;
        else {
            free(l.talks);
            l.talks = list;
            l.talk_count = count;
            for (int i = 0; i < count; ++i) phone_name(l.talks[i].number, l.talks[i].name);
        }
    }
    if (tables & RECORDS_LOG) {
        int all = records_call_count(&l.records), missed = records_missed(&l.records);
        if (all < 0 || missed < 0) stale |= RECORDS_LOG;
        else l.log_count = all, l.missed = missed;
    }
    // The service may be writing. Anything worse ends with a new file.
    l.stale = l.records.db && !l.records.damaged ? stale : 0;
    l.read_at = l.now + READ_AGAIN;
    l.changed = true;
}

static void reopen(void)
{
    records_close(&l.records);
    records_open(&l.records, PHONE_RECORDS, false);
    load(EVERYTHING);
}

// Messages from the phone service

static bool from_service(sd_bus_message *m)
{
    const char *sender = sd_bus_message_get_sender(m);
    return sender && *l.owner && !strcmp(sender, l.owner) && !sd_bus_message_is_method_error(m, NULL);
}

// A signal and the reply to a Get method read alike, and the later one is right.
static int on_status(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    int available, modem, sim, registration, signal;
    if (!from_service(m) || sd_bus_message_read(m, PHONE_STATUS, &available, &modem, &sim, &registration,
                                                &signal) <= 0) return 0;
    l.status.modem = modem;
    l.status.sim = sim;
    l.status.registration = registration;
    l.status.signal = signal;
    l.changed = true;
    return 0;
}

static int on_detail(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    int radio, blocked, tries, state, country;
    const char *name, *emergency;
    if (!from_service(m) || sd_bus_message_read(m, PHONE_DETAIL, &radio, &blocked, &tries, &state, &name,
                                                &emergency, &country) <= 0) return 0;
    l.status.known = true;
    l.status.radio = radio;
    l.blocked = blocked;
    l.status.tries = tries;
    l.status.data = state;
    l.status.country = country;
    records_copy(l.status.operator_name, sizeof l.status.operator_name, name);
    snprintf(l.emergency, sizeof l.emergency, "%s", emergency);
    l.changed = true;
    return 0;
}

// This one also counts while the phone sleeps.
static int64_t boot_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_BOOTTIME, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int on_time(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    int64_t wall;
    int offset;
    if (!from_service(m) || sd_bus_message_read(m, PHONE_TIME, &wall, &offset) <= 0) return 0;
    l.network_time = wall;
    l.network_at = boot_ms();
    l.network_offset = offset;
    l.changed = true;
    return 0;
}

static int rank(enum call_state state)
{
    return state == CALL_INCOMING || state == CALL_WAITING ? 0 : state == CALL_HELD ? 2 : state == CALL_ENDED ? 3 : 1;
}

static void add_call(const struct phone_call *call, int64_t until)
{
    int i = l.call_count;
    if (i == (int)(sizeof l.calls / sizeof l.calls[0])) return;
    for (; i && rank(l.calls[i - 1].call.state) > rank(call->state); --i) l.calls[i] = l.calls[i - 1];
    l.calls[i].call = *call;
    l.calls[i].until = until;
    ++l.call_count;
}

static void drop_calls(bool over)
{
    int kept = 0;
    for (int i = 0; i < l.call_count; ++i) {
        bool ended = l.calls[i].call.state == CALL_ENDED;
        if (over ? !ended || l.calls[i].until > l.now : ended) l.calls[kept++] = l.calls[i];
    }
    if (over && kept != l.call_count) l.changed = true;
    l.call_count = kept;
}

static int on_calls(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    if (!from_service(m) || sd_bus_message_enter_container(m, 'a', "(uiixs)") <= 0) return 0;
    drop_calls(false);
    unsigned id;
    int state, end, route, muted;
    int64_t since;
    const char *number;
    while (sd_bus_message_read(m, "(uiixs)", &id, &state, &end, &since, &number) > 0) {
        struct phone_call c = {.id = id, .state = state, .end = end, .since = since};
        snprintf(c.number, sizeof c.number, "%s", number);
        phone_name(c.number, c.name);
        add_call(&c, l.now + LINGER);
    }
    sd_bus_message_exit_container(m);
    if (sd_bus_message_read(m, "ib", &route, &muted) > 0) l.audio = (struct phone_audio){route, muted};
    l.changed = true;
    return 0;
}

static int on_records(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    unsigned tables;
    if (!from_service(m) || sd_bus_message_read(m, "u", &tables) <= 0) return 0;
    if (tables & RECORDS_FILE || !l.records.db) reopen();
    else load(tables | l.stale);
    return 0;
}

static int on_event(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    int kind;
    const char *number, *text;
    if (!from_service(m) || sd_bus_message_read(m, "iss", &kind, &number, &text) <= 0) return 0;
    if (l.event_count == EVENTS) memmove(l.events, l.events + 1, --l.event_count * sizeof *l.events);
    struct phone_event *e = &l.events[l.event_count++];
    *e = (struct phone_event){.kind = kind};
    snprintf(e->number, sizeof e->number, "%s", number);
    records_copy(e->text, sizeof e->text, text);
    phone_name(e->number, e->name);
    l.changed = true;
    return 0;
}

static void forget(void)
{
    for (int i = 0; i < 4; ++i) l.asked[i] = sd_bus_slot_unref(l.asked[i]);
    l.changed |= l.status.known || l.call_count;
    *l.owner = 0;
    l.status = unknown;
    l.blocked = false;
    l.network_time = 0;
    l.call_count = 0;
    l.audio = (struct phone_audio){0};
}

// Goes to the service that's there and never starts one.
static int vsend(sd_bus_slot **slot, sd_bus_message_handler_t reply, const char *member, const char *types,
                 va_list values)
{
    sd_bus_message *m = NULL;
    if (!l.bus || !*l.owner) return -ENOTCONN;
    int r = sd_bus_message_new_method_call(l.bus, &m, l.owner, PHONE_PATH, PHONE, member);
    if (r >= 0) r = sd_bus_message_appendv(m, types, values);
    if (r >= 0) r = sd_bus_message_set_auto_start(m, false);
    if (r >= 0) r = reply ? sd_bus_call_async(l.bus, slot, m, reply, NULL, 0) : sd_bus_send(l.bus, m, NULL);
    sd_bus_message_unref(m);
    return r;
}

static int get(sd_bus_slot **slot, sd_bus_message_handler_t reply, const char *member, ...)
{
    va_list none;
    va_start(none, member);
    int r = vsend(slot, reply, member, "", none);
    va_end(none);
    return r;
}

static int command(const char *member, const char *types, ...)
{
    va_list values;
    va_start(values, types);
    int r = vsend(NULL, NULL, member, types, values);
    va_end(values);
    return r;
}

static int owner(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *name = "";
    bool none = sd_bus_message_is_method_error(m, SD_BUS_ERROR_NAME_HAS_NO_OWNER);
    forget();
    if (!none && sd_bus_message_is_method_error(m, NULL)) l.failed = true;
    if (sd_bus_message_is_signal(m, DBUS, "NameOwnerChanged")) sd_bus_message_skip(m, "ss");
    if (none || l.failed || sd_bus_message_read(m, "s", &name) <= 0 || strlen(name) >= sizeof l.owner) return 0;
    strcpy(l.owner, name);
    if (!*name) return 0;
    if (get(&l.asked[0], on_status, "GetStatus") < 0 || get(&l.asked[1], on_detail, "GetDetail") < 0 ||
        get(&l.asked[2], on_calls, "GetCalls") < 0 || get(&l.asked[3], on_time, "GetTime") < 0) l.failed = true;
    // It has repaired what a power cut left, which a reader can't do itself.
    reopen();
    return 0;
}

static int installed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    if (sd_bus_message_is_method_error(m, NULL)) l.failed = true;
    return 0;
}

static void disconnect(void)
{
    forget();
    l.bus = sd_bus_close_unref(l.bus);
    l.failed = l.more = false;
    l.retry_at = l.now + RECONNECT;
}

static bool connect(void)
{
#define FROM(name, iface, path, member) "type='signal',sender='" name "',interface='" iface \
                                        "',path='" path "',member='" member "'"
    static const struct { const char *match; sd_bus_message_handler_t handler; } matches[] = {
        {FROM(PHONE, PHONE, PHONE_PATH, "StatusChanged"), on_status},
        {FROM(PHONE, PHONE, PHONE_PATH, "DetailChanged"), on_detail},
        {FROM(PHONE, PHONE, PHONE_PATH, "CallsChanged"), on_calls},
        {FROM(PHONE, PHONE, PHONE_PATH, "TimeChanged"), on_time},
        {FROM(PHONE, PHONE, PHONE_PATH, "RecordsChanged"), on_records},
        {FROM(PHONE, PHONE, PHONE_PATH, "Event"), on_event},
        {FROM(DBUS, DBUS, BUS_PATH, "NameOwnerChanged") ",arg0='" PHONE "'", owner},
    };
    if (sd_bus_open_system(&l.bus) < 0 || sd_bus_set_method_call_timeout(l.bus, 2000000) < 0) return false;
    for (size_t i = 0; i < sizeof matches / sizeof matches[0]; ++i)
        if (sd_bus_add_match_async(l.bus, NULL, matches[i].match, matches[i].handler, installed, NULL) < 0)
            return false;
    return sd_bus_call_method_async(l.bus, NULL, DBUS, BUS_PATH, DBUS, "GetNameOwner", owner, NULL, "s", PHONE) >= 0;
}

// The shell's side

static int64_t monotonic(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

void phone_open(void)
{
    l.now = monotonic();
    reopen();
}

void phone_close(void)
{
    disconnect();
    records_close(&l.records);
    free(l.people);
    free(l.talks);
    memset(&l, 0, sizeof l);
    l.status = unknown;
}

static void dispatch(void)
{
    if (!l.bus) {
        if (l.now < l.retry_at) return;
        if (!connect()) {
            disconnect();
            return;
        }
    }
    l.more = false;
    for (int i = 0; i < 16; ++i) {
        int r = sd_bus_process(l.bus, NULL);
        if (l.failed || (r < 0 && r != -EINTR)) {
            disconnect();
            return;
        }
        if (!r) return;
    }
    l.more = true;
}

bool phone_update(int64_t now)
{
    l.now = now;
    dispatch();
    drop_calls(true);
    if (l.stale && now >= l.read_at) load(l.stale);
    bool changed = l.changed;
    l.changed = false;
    return changed;
}

static int sooner(int timeout, int64_t until, int64_t now)
{
    int64_t left = until > now ? until - now : 0;
    if (left > INT_MAX) left = INT_MAX;
    return timeout < 0 || left < timeout ? (int)left : timeout;
}

int phone_wait(struct pollfd *peer, int timeout, int64_t now)
{
    *peer = (struct pollfd){.fd = -1};
    if (l.more || l.changed) return 0;
    for (int i = 0; i < l.call_count; ++i)
        if (l.calls[i].call.state == CALL_ENDED) timeout = sooner(timeout, l.calls[i].until, now);
    if (l.stale) timeout = sooner(timeout, l.read_at, now);
    if (!l.bus) return sooner(timeout, l.retry_at, now);
    uint64_t until;
    int fd = sd_bus_get_fd(l.bus), events = sd_bus_get_events(l.bus);
    if (fd < 0 || events < 0 || sd_bus_get_timeout(l.bus, &until) < 0) {
        disconnect();
        return 0;
    }
    *peer = (struct pollfd){.fd = fd, .events = events};
    return until == UINT64_MAX ? timeout : sooner(timeout, (until + 999) / 1000, now);
}

void phone_status(struct phone_status *out)
{
    *out = l.status.known ? l.status : unknown;
    if (l.blocked && out->sim == PHONE_SIM_LOCKED) out->sim = PHONE_SIM_BLOCKED;
}

void phone_radio(bool on) { command("Radio", "b", on); }
void phone_data(bool on) { command("Data", "b", on); }
void phone_unlock(const char *pin) { command("Unlock", "s", pin); }
void phone_unblock(const char *puk, const char *pin) { command("Unblock", "ss", puk, pin); }

bool phone_time(struct phone_time *out)
{
    int64_t age = boot_ms() - l.network_at;
    *out = (struct phone_time){.wall = l.network_time + age, .age = age, .offset = l.network_offset};
    return l.network_time != 0;
}

bool phone_apn(struct phone_apn *out)
{
    char roaming[2];
    bool read = records_get(&l.records, "apn", out->name, sizeof out->name);
    read &= records_get(&l.records, "apn_user", out->user, sizeof out->user);
    read &= records_get(&l.records, "apn_password", out->password, sizeof out->password);
    read &= records_get(&l.records, "roaming", roaming, sizeof roaming);
    out->roaming = *roaming == '1';
    return read;
}

void phone_apn_save(const struct phone_apn *apn)
{
    command("Apn", "sssb", apn->name, apn->user, apn->password, apn->roaming);
}

int phone_calls(struct phone_call out[PHONE_CALLS])
{
    int n = l.call_count < PHONE_CALLS ? l.call_count : PHONE_CALLS;
    for (int i = 0; i < n; ++i) out[i] = l.calls[i].call;
    return n;
}

struct phone_audio phone_audio(void) { return l.audio; }

bool phone_emergency(const char *number)
{
    char clean[PHONE_NUMBER], word[PHONE_NUMBER + 2];
    if (!phone_dialable(number, clean)) return false;
    snprintf(word, sizeof word, " %s ", clean);
    return strstr(*l.emergency ? l.emergency : PHONE_EMERGENCY, word);
}

bool phone_dial(const char *number)
{
    char clean[PHONE_NUMBER];
    return phone_dialable(number, clean) && (l.status.radio || phone_emergency(clean)) &&
           command("Dial", "s", clean) >= 0;
}

void phone_answer(unsigned id) { command("Answer", "u", id); }
void phone_hang_up(unsigned id) { command("HangUp", "u", id); }
void phone_swap(void) { command("Swap", ""); }
void phone_tone(char key) { command("Tone", "s", (char[]){key, 0}); }
void phone_mute(bool on) { command("Mute", "b", on); }
void phone_speaker(bool on) { command("Route", "i", on ? ROUTE_SPEAKER : ROUTE_EARPIECE); }

// People

static bool wanted(const struct contact *c, const char *filter)
{
    return !filter || !*filter || phone_matches(filter, c->name, c->number);
}

int phone_contact_count(const char *filter)
{
    int n = 0;
    for (int i = 0; i < l.people_count; ++i) n += wanted(&l.people[i], filter);
    return n;
}

int phone_contacts(const char *filter, int first, struct contact *out, int max)
{
    int n = 0;
    for (int i = 0; i < l.people_count && n < max; ++i)
        if (wanted(&l.people[i], filter) && first-- <= 0) out[n++] = l.people[i];
    return n;
}

bool phone_contact(int64_t id, struct contact *out)
{
    for (int i = 0; i < l.people_count; ++i) {
        if (l.people[i].id != id) continue;
        *out = l.people[i];
        return true;
    }
    return false;
}

void phone_contact_save(const struct contact *c) { command("SaveContact", "xss", c->id, c->name, c->number); }
void phone_contact_delete(int64_t id) { command("DeleteContact", "x", id); }

bool phone_name(const char *number, char out[PHONE_NAME])
{
    for (int i = 0; i < l.people_count; ++i) {
        if (!phone_same_number(l.people[i].number, number)) continue;
        strcpy(out, l.people[i].name);
        return true;
    }
    return false;
}

// Texts

int phone_conversation_count(void) { return l.talk_count; }

int phone_conversations(int first, struct conversation *out, int max)
{
    int n = l.talk_count - first;
    if (first < 0 || n <= 0) return 0;
    if (n > max) n = max;
    memcpy(out, l.talks + first, n * sizeof *out);
    return n;
}

int phone_unread(void)
{
    int n = 0;
    for (int i = 0; i < l.talk_count; ++i) n += l.talks[i].unread;
    return n;
}

// Only when there's something to do. A screen may ask for this each time it
// draws, and the answer makes it draw again.
void phone_conversation_read(const char *number)
{
    for (int i = 0; i < l.talk_count; ++i) {
        const char *known = l.talks[i].number;
        if (!l.talks[i].unread || (strcmp(known, number) && !phone_same_number(known, number))) continue;
        command("ReadConversation", "s", number);
        return;
    }
}

void phone_conversation_delete(const char *number) { command("DeleteConversation", "s", number); }

int phone_sms_count(const char *number)
{
    int n = records_text_count(&l.records, number);
    return n < 0 ? 0 : n;
}

bool phone_sms(const char *number, int back, struct sms *out) { return records_text(&l.records, number, back, out); }

bool phone_sms_send(const char *number, const char *text)
{
    char clean[PHONE_NUMBER];
    return phone_dialable(number, clean) && *text && strlen(text) < PHONE_TEXT && l.status.radio &&
           command("SendText", "ss", clean, text) >= 0;
}

void phone_sms_retry(int64_t id) { command("RetryText", "x", id); }
void phone_sms_delete(int64_t id) { command("DeleteText", "x", id); }
void phone_draft(const char *number, char out[PHONE_TEXT]) { records_draft(&l.records, number, out); }
void phone_draft_save(const char *number, const char *text) { command("SaveDraft", "ss", number, text); }

// Call history

int phone_record_count(void) { return l.log_count; }

int phone_records(int first, struct call_record *out, int max)
{
    int n = first < 0 ? 0 : records_calls(&l.records, first, out, max);
    for (int i = 0; i < n; ++i) phone_name(out[i].number, out[i].name);
    return n;
}

void phone_records_seen(int64_t id) { if (l.missed) command("SeenCalls", "x", id); }
void phone_record_delete(int64_t id) { command("DeleteCall", "x", id); }
int phone_missed(void) { return l.missed; }

bool phone_event(struct phone_event *out)
{
    if (!l.event_count) return false;
    *out = l.events[0];
    memmove(l.events, l.events + 1, --l.event_count * sizeof *l.events);
    return true;
}
