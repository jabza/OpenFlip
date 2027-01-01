// OpenFlip's phone service: ModemManager's only client. It reads the modem's
// state here. Calls, texts, data and records have files of their own.
#define _POSIX_C_SOURCE 200809L
#include "service.h"
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>

static const struct status unknown = {
    .modem = UNKNOWN, .sim = UNKNOWN, .registration = UNKNOWN, .signal = UNKNOWN,
    .tries = UNKNOWN, .power = UNKNOWN, .country = UNKNOWN
};

int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

int64_t wall_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    return t.tv_sec < 1767225600 ? 0 : (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; // 2026
}

// MMModemState and MMModemLock numbers are public D-Bus ABI. Never turn
// an unfamiliar state, a PIN2 restriction or a stale sample into readiness.
static int modem_state(int state)
{
    switch (state) {
    case -1: return PHONE_MODEM_FAILED;
    case 1: case 4: case 5: return PHONE_MODEM_TRANSITION;
    case 2: return PHONE_MODEM_LOCKED;
    case 3: return PHONE_MODEM_DISABLED;
    case 6: case 7: case 8: case 9: case 10: case 11: return PHONE_MODEM_ENABLED;
    default: return UNKNOWN;
    }
}

enum { LOCK_NONE = 1, LOCK_PIN, LOCK_PUK = 4 };
static int sim_state(int present, unsigned lock)
{
    if (present != 1) return present;
    if (lock == LOCK_NONE) return PHONE_SIM_READY;
    return lock == LOCK_PIN || lock == LOCK_PUK ? PHONE_SIM_LOCKED : UNKNOWN;
}

static int registration(unsigned code)
{
    // Preserve 3GPP registration distinctions including restricted service.
    return code <= 11 && code != 4 ? (int)code : UNKNOWN;
}

// Home or roaming, without the SMS-only and emergency-only kinds.
bool registered(const struct service *s)
{
    int code = s->current.registration;
    return code == 1 || code == 5 || code == 9 || code == 10;
}

// The first three digits of a network's code. 234 is the United Kingdom.
static int country(const char *code)
{
    size_t n = strspn(code, "0123456789");
    return (n == 5 || n == 6) && !code[n] ? (code[0] - '0') * 100 + (code[1] - '0') * 10 + code[2] - '0' : UNKNOWN;
}

static int quality(unsigned percent, int recent)
{
    return recent && percent <= 100 ? (int)percent : UNKNOWN;
}

// Introspect the Modem subtree for its numeric child only. GetManagedObjects
// would also fetch private properties. Never guess between multiple modems.
static int discover(const char *xml, char path[64])
{
    *path = 0;
    if (!strstr(xml, "<node")) return UNKNOWN;
    const char *tag = xml;
    while ((tag = strstr(tag, "<node "))) {
        tag += 6;
        if (strncmp(tag, "name=", 5) || (tag[5] != '"' && tag[5] != '\'')) continue;
        const char *name = tag + 6;
        size_t n = strspn(name, "0123456789");
        if (!n) continue;
        if (*path || n > 10 || name[n] != tag[5]) return UNKNOWN;
        snprintf(path, 64, MODEMS "/%.*s", (int)n, name);
    }
    return *path ? 1 : 0;
}

// D-Bus helpers

// Calls address the existing unique owner, so even a race with shutdown cannot
// activate ModemManager.
int ask(struct service *s, sd_bus_slot **slot, const char *path, const char *interface, const char *member,
        sd_bus_message_handler_t reply, void *data, int seconds, const char *types, ...)
{
    sd_bus_message *m = NULL;
    if (!*s->owner || !*path) return -ENOTCONN;
    int r = sd_bus_message_new_method_call(s->bus, &m, s->owner, path, interface, member);
    va_list values;
    va_start(values, types);
    if (r >= 0) r = sd_bus_message_appendv(m, types, values);
    va_end(values);
    if (r >= 0) r = sd_bus_message_set_auto_start(m, false);
    if (r >= 0) r = reply ? sd_bus_call_async(s->bus, slot, m, reply, data, seconds * 1000000ull)
                          : sd_bus_send(s->bus, m, NULL);
    sd_bus_message_unref(m);
    return r;
}

int read_fields(sd_bus_message *m, const struct field *fields)
{
    int r = sd_bus_message_enter_container(m, 'a', "{sv}");
    while (r >= 0 && (r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        const char *name, *type;
        r = sd_bus_message_read(m, "s", &name);
        const struct field *f = fields;
        while (r >= 0 && f->name && strcmp(f->name, name)) ++f;
        if (r >= 0) r = sd_bus_message_peek_type(m, NULL, &type);
        if (r < 0) break;
        if (!f->name || strcmp(type, f->type)) r = sd_bus_message_skip(m, "v");
        else if (*type != 'a') r = sd_bus_message_read(m, "v", type, f->value);
        else {
            r = sd_bus_message_enter_container(m, 'v', type);
            if (r >= 0) r = read_fields(m, f->value);
            if (r >= 0) r = sd_bus_message_exit_container(m);
        }
        if (r >= 0) r = sd_bus_message_exit_container(m);
    }
    return r < 0 ? r : sd_bus_message_exit_container(m);
}

bool failed(sd_bus_message *m) { return sd_bus_message_is_method_error(m, NULL) > 0; }

int refuse(sd_bus_error *error, const char *name) { return sd_bus_error_set(error, name, NULL); }

int done(sd_bus_message *m, int r) { return r < 0 ? r : sd_bus_reply_method_return(m, ""); }

// The service's own state

static int status_append(sd_bus_message *m, const struct service *s)
{
    return sd_bus_message_append(m, PHONE_STATUS, *s->owner != 0, s->current.modem, s->current.sim,
                                 s->current.registration, s->current.signal);
}

static int detail_append(sd_bus_message *m, const struct service *s)
{
    return sd_bus_message_append(m, PHONE_DETAIL, s->radio, s->current.blocked, s->current.tries,
                                 s->data_state, s->current.operator_name, s->emergency, s->current.country);
}

int answer(sd_bus_message *m, struct service *s, append_fn *append)
{
    sd_bus_message *reply = NULL;
    int r = sd_bus_message_new_method_return(m, &reply);
    if (r >= 0) r = append(reply, s);
    if (r >= 0) r = sd_bus_send(s->bus, reply, NULL);
    sd_bus_message_unref(reply);
    return r;
}

void announce(struct service *s, const char *signal, append_fn *append)
{
    sd_bus_message *m = NULL;
    if (sd_bus_message_new_signal(s->bus, &m, PHONE_PATH, PHONE, signal) >= 0 && append(m, s) >= 0)
        sd_bus_send(s->bus, m, NULL);
    sd_bus_message_unref(m);
}

static int get_status(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    return answer(m, data, status_append);
}

static int get_detail(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    return answer(m, data, detail_append);
}

void detail_changed(struct service *s) { announce(s, "DetailChanged", detail_append); }

void records_changed(struct service *s, unsigned tables)
{
    sd_bus_emit_signal(s->bus, PHONE_PATH, PHONE, "RecordsChanged", "u", tables);
}

void event(struct service *s, int kind, const char *number, const char *text)
{
    sd_bus_emit_signal(s->bus, PHONE_PATH, PHONE, "Event", "iss", kind, number, text);
}

static void publish(struct service *s, const struct status *value, bool owner_changed)
{
    struct status old = s->current;
    s->current = *value;
    if (owner_changed || old.modem != value->modem || old.sim != value->sim ||
        old.registration != value->registration || old.signal != value->signal)
        announce(s, "StatusChanged", status_append);
    if (old.blocked != value->blocked || old.tries != value->tries || old.country != value->country ||
        strcmp(old.operator_name, value->operator_name)) detail_changed(s);
}

// Radio. Nothing may transmit unless the owner turned it on. That's saved, and
// off on a new phone. The single exception is in calls.c: dialling an emergency
// number turns it on, and it stays on so that the emergency service can call
// back.

static int silenced(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)m, (void)error;
    struct service *s = data;
    s->silencing = sd_bus_slot_unref(s->silencing);
    if (!s->radio) device_radio(s, false);
    return 0;
}

// Tells the modem once. If it refuses, the owner's next choice, a new modem or
// a successful change gives it another chance. Nothing here repeats by itself.
// With the radio off the modem first says goodbye to the network. Then, or if
// it's in no state to do so, its processor is stopped.
static void radio_update(struct service *s)
{
    int modem = s->current.modem, power = s->current.power;
    bool low = power == POWER_LOW || power == POWER_OFF;
    if (modem == PHONE_MODEM_LOCKED || (s->radio ? modem == PHONE_MODEM_ENABLED : low)) s->asked = false;
    // A locked one isn't on a network. ModemManager couldn't wake it up again.
    bool awake = !low && (modem == PHONE_MODEM_DISABLED || modem == PHONE_MODEM_ENABLED ||
                          modem == PHONE_MODEM_FAILED);
    if (!s->radio && awake && !s->asked) {
        // Disabling alone leaves the radio on. Low power also disables.
        s->asked = true;
        ask(s, &s->silencing, s->modem, MODEM, "SetPowerState", silenced, s, 30, "u", POWER_LOW);
    }
    if (!s->radio && !s->silencing) device_radio(s, false);
    if (!s->radio || s->asked) return;
    if (modem == PHONE_MODEM_DISABLED) {
        s->asked = true;
        ask(s, NULL, s->modem, MODEM, "Enable", NULL, NULL, 0, "b", true);
    } else if (modem == PHONE_MODEM_FAILED && low) {
        // No usable SIM. The modem still has to be awake for emergency calls.
        s->asked = true;
        ask(s, NULL, s->modem, MODEM, "SetPowerState", NULL, NULL, 0, "u", POWER_ON);
    }
}

void radio_again(struct service *s)
{
    s->told = UNKNOWN;
    // ModemManager tells about the modem in a moment if it's there.
    if (s->radio && !*s->owner) device_radio(s, true);
    else if (!*s->owner || s->current.modem != UNKNOWN) radio_update(s);
}

void radio_set(struct service *s, bool on)
{
    if (s->radio != on) {
        s->radio = on;
        records_set(&s->records, "radio", on ? "1" : "0");
        detail_changed(s);
        data_again(s);
    }
    s->asked = false;
    s->told = UNKNOWN;
    s->silencing = sd_bus_slot_unref(s->silencing);
    if (on && !*s->modem) device_radio(s, true);
    if (!on) calls_end(s);
    radio_update(s);
}

static int set_radio(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    int on, r = sd_bus_message_read(m, "b", &on);
    if (r < 0) return r;
    radio_set(data, on);
    return done(m, 0);
}

// SIM codes. Every request spends one of the few attempts, so each one comes
// from a key press and goes to the SIM once, whatever the answer is.

static int refresh(struct service *s);

static int unlocked(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)m, (void)error;
    struct service *s = data;
    s->unlocking = sd_bus_slot_unref(s->unlocking);
    return refresh(s);
}

static bool is_code(const char *text, size_t shortest)
{
    size_t n = strlen(text);
    return n >= shortest && n <= 8 && strspn(text, "0123456789") == n;
}

static int set_unlock(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    const char *puk = NULL, *pin;
    bool unblock = sd_bus_message_has_signature(m, "ss");
    int r = unblock ? sd_bus_message_read(m, "ss", &puk, &pin) : sd_bus_message_read(m, "s", &pin);
    if (r < 0) return r;
    if (!is_code(pin, 4) || (unblock && !is_code(puk, 8))) return refuse(error, INVALID);
    if (s->unlocking || s->current.sim != PHONE_SIM_LOCKED || s->current.blocked != unblock)
        return refuse(error, PHONE_ERROR_BUSY);
    r = unblock ? ask(s, &s->unlocking, s->sim, SIM, "SendPuk", unlocked, s, 60, "ss", puk, pin)
                : ask(s, &s->unlocking, s->sim, SIM, "SendPin", unlocked, s, 60, "s", pin);
    return done(m, r);
}

// Reader. One question at a time, and another round if something changed.

enum { DISCOVER, STATE, CARD, LOCK, REGISTRATION, SIGNAL, OPERATOR, COUNTRY, POWER, RETRIES, EMERGENCY, COMPLETE };
static const struct { const char *interface, *name; } properties[] = {
    [STATE] = {MODEM, "State"}, [CARD] = {MODEM, "Sim"}, [LOCK] = {MODEM, "UnlockRequired"},
    [REGISTRATION] = {CELL, "RegistrationState"}, [SIGNAL] = {MODEM, "SignalQuality"},
    [OPERATOR] = {CELL, "OperatorName"}, [COUNTRY] = {CELL, "OperatorCode"}, [POWER] = {MODEM, "PowerState"},
    [RETRIES] = {MODEM, "UnlockRetries"}, [EMERGENCY] = {SIM, "EmergencyNumbers"}
};

static bool needed(const struct service *s, int stage)
{
    switch (stage) {
    case REGISTRATION: case SIGNAL: case OPERATOR: case COUNTRY: return s->next.modem == PHONE_MODEM_ENABLED;
    case RETRIES: return s->next.sim == PHONE_SIM_LOCKED;
    case EMERGENCY: return *s->card;
    default: return true;
    }
}

static void read_retries(struct service *s, sd_bus_message *m)
{
    unsigned lock, left;
    if (sd_bus_message_enter_container(m, 'v', "a{uu}") <= 0 ||
        sd_bus_message_enter_container(m, 'a', "{uu}") <= 0) return;
    while (sd_bus_message_read(m, "{uu}", &lock, &left) > 0)
        if (lock == (s->next.blocked ? LOCK_PUK : LOCK_PIN) && left < 100) s->next.tries = left;
}

static void read_emergency(struct service *s, sd_bus_message *m)
{
    const char *number;
    strcpy(s->sim_emergency, " ");
    if (sd_bus_message_enter_container(m, 'v', "as") <= 0 ||
        sd_bus_message_enter_container(m, 'a', "s") <= 0) return;
    while (sd_bus_message_read(m, "s", &number) > 0) {
        size_t used = strlen(s->sim_emergency), n = strlen(number);
        if (!n || n > 8 || strspn(number, "0123456789") != n ||
            used + n + 2 > sizeof s->sim_emergency) continue;
        sprintf(s->sim_emergency + used, "%s ", number);
    }
}

static void read_property(struct service *s, sd_bus_message *m)
{
    int i, recent;
    unsigned u;
    const char *str;
    switch (s->stage) {
    case STATE:
        if (sd_bus_message_read(m, "v", "i", &i) > 0) s->next.modem = modem_state(i);
        break;
    case CARD:
        if (sd_bus_message_read(m, "v", "o", &str) > 0) {
            s->present = strcmp(str, "/") != 0;
            if (s->present) snprintf(s->card, sizeof s->card, "%s", str);
            else s->next.sim = PHONE_SIM_ABSENT, *s->sim_emergency = 0;
        }
        break;
    case LOCK:
        if (sd_bus_message_read(m, "v", "u", &u) > 0) {
            s->next.sim = sim_state(s->present, u);
            s->next.blocked = s->next.sim == PHONE_SIM_LOCKED && u == LOCK_PUK;
        }
        break;
    case REGISTRATION:
        if (sd_bus_message_read(m, "v", "u", &u) > 0) s->next.registration = registration(u);
        break;
    case SIGNAL:
        if (sd_bus_message_read(m, "v", "(ub)", &u, &recent) > 0) s->next.signal = quality(u, recent);
        break;
    case OPERATOR:
        if (sd_bus_message_read(m, "v", "s", &str) > 0)
            snprintf(s->next.operator_name, sizeof s->next.operator_name, "%s", str);
        break;
    case COUNTRY:
        if (sd_bus_message_read(m, "v", "s", &str) > 0) s->next.country = country(str);
        break;
    case POWER:
        if (sd_bus_message_read(m, "v", "u", &u) > 0) s->next.power = u;
        break;
    case RETRIES: read_retries(s, m); break;
    case EMERGENCY: read_emergency(s, m); break;
    }
}

static void update_emergency(struct service *s)
{
    char all[sizeof s->emergency];
    snprintf(all, sizeof all, "%s%s", PHONE_EMERGENCY, *s->sim_emergency ? s->sim_emergency + 1 : "");
    if (!strcmp(all, s->emergency)) return;
    strcpy(s->emergency, all);
    detail_changed(s);
}

// The modem or all of ModemManager is gone.
static void forget(struct service *s)
{
    s->asked = false;
    s->unlocking = sd_bus_slot_unref(s->unlocking);
    *s->modem = *s->sim = 0;
    calls_lost(s);
    texts_lost(s);
    data_lost(s);
    s->silencing = sd_bus_slot_unref(s->silencing);
}

// A whole round was read. What follows from a change starts here.
static void settled(struct service *s)
{
    bool moved = strcmp(s->modem, s->path), changed = moved || s->current.modem != s->next.modem;
    if (moved) {
        forget(s);
        strcpy(s->modem, s->path);
    }
    strcpy(s->sim, s->card);
    ++s->rounds;
    publish(s, &s->next, false);
    update_emergency(s);
    radio_update(s);
    if (changed) {
        calls_scan(s);
        texts_scan(s);
    }
    data_update(s);
    time_update(s);
}

static int query(struct service *s, int stage);

static int reply(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct service *s = data;
    s->pending = sd_bus_slot_unref(s->pending);
    int next = s->stage + 1;
    if (s->stage == DISCOVER) {
        int found = UNKNOWN;
        const char *xml;
        if (sd_bus_message_is_method_error(m, SD_BUS_ERROR_UNKNOWN_OBJECT)) found = 0;
        else if (!failed(m) && sd_bus_message_read(m, "s", &xml) > 0) found = discover(xml, s->path);
        if (found != 1) {
            *s->path = 0;
            s->next.modem = found == 0 ? PHONE_MODEM_ABSENT : UNKNOWN;
            next = COMPLETE;
        }
    } else if (sd_bus_message_is_method_error(m, SD_BUS_ERROR_UNKNOWN_OBJECT) ||
               sd_bus_message_is_method_error(m, SD_BUS_ERROR_NO_REPLY) ||
               sd_bus_message_is_method_error(m, SD_BUS_ERROR_TIMEOUT)) {
        // A vanished or unresponsive modem must not leave stale signal bars.
        s->next = unknown;
        next = COMPLETE;
    } else if (!failed(m)) read_property(s, m);
    while (next < COMPLETE && !needed(s, next)) ++next;
    if (next < COMPLETE) return query(s, next);
    if (s->dirty) return query(s, DISCOVER);
    settled(s);
    return 0;
}

static int query(struct service *s, int stage)
{
    s->stage = stage;
    int r;
    if (stage == DISCOVER) {
        s->dirty = false;
        s->next = unknown;
        s->present = UNKNOWN;
        *s->card = 0;
        r = ask(s, &s->pending, MODEMS, DBUS ".Introspectable", "Introspect", reply, s, 2, "");
    } else {
        r = GET(s, &s->pending, stage == EMERGENCY ? s->card : s->path,
                properties[stage].interface, properties[stage].name, reply, s);
    }
    if (r < 0) publish(s, &unknown, false);
    return 0;
}

static int refresh(struct service *s)
{
    if (!s->pending) return query(s, DISCOVER);
    s->dirty = true;
    return 0;
}

static int owner(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct service *s = data;
    const char *name = "";
    bool signal = sd_bus_message_is_signal(m, DBUS, "NameOwnerChanged");
    if (signal) {
        if (sd_bus_message_skip(m, "ss") < 0 || sd_bus_message_read(m, "s", &name) <= 0) return 0;
    } else if (!failed(m) && sd_bus_message_read(m, "s", &name) <= 0) return 0;
    if ((*name && *name != ':') || strlen(name) >= sizeof s->owner) return 0;
    s->pending = sd_bus_slot_unref(s->pending);
    *s->owner = *s->path = *s->sim_emergency = 0;
    forget(s);
    strcpy(s->owner, name);
    publish(s, &unknown, signal || *name);
    update_emergency(s);
    if (!*name) calls_scan(s);
    // One that stopped isn't started again from here, or a crash would repeat.
    if (!signal || *name) radio_again(s);
    return *name ? query(s, DISCOVER) : 0;
}

static bool from_modem(const struct service *s, sd_bus_message *m)
{
    const char *sender = sd_bus_message_get_sender(m);
    return sender && *s->owner && !strcmp(sender, s->owner);
}

static int changed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct service *s = data;
    if (!from_modem(s, m)) return 0;
    if (sd_bus_message_is_signal(m, DBUS ".ObjectManager", "InterfacesRemoved")) {
        s->pending = sd_bus_slot_unref(s->pending);
        publish(s, &unknown, false);
    }
    return refresh(s);
}

// Every other signal goes to the file that deals with it.
#define FORWARD(function, target) \
    static int function(sd_bus_message *m, void *data, sd_bus_error *error) \
    { return from_modem(data, m) ? target(m, data, error) : 0; }
FORWARD(on_call_added, call_added)
FORWARD(on_call_changed, call_changed)
FORWARD(on_text_changed, text_changed)
FORWARD(on_link_changed, link_changed)
FORWARD(on_time_changed, time_changed)

// Commands lack the unprivileged flag, so sd-bus itself turns away everyone but
// root, behind the same rule in the bus policy.
#define COMMAND(name, in, function) SD_BUS_METHOD(name, in, "", function, 0)
static const sd_bus_vtable api[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("GetStatus", "", PHONE_STATUS, get_status, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetDetail", "", PHONE_DETAIL, get_detail, 0),
    SD_BUS_METHOD("GetCalls", "", PHONE_CALLS_ALL, calls_get, 0),
    SD_BUS_METHOD("GetLink", "", PHONE_LINK, link_get, 0),
    SD_BUS_METHOD("GetTime", "", PHONE_TIME, time_get, 0),
    COMMAND("Radio", "b", set_radio),
    COMMAND("Data", "b", data_set),
    COMMAND("Apn", "sssb", apn_set),
    COMMAND("Unlock", "s", set_unlock),
    COMMAND("Unblock", "ss", set_unlock),
    COMMAND("Dial", "s", call_dial),
    COMMAND("Answer", "u", call_answer),
    COMMAND("HangUp", "u", call_hang_up),
    COMMAND("Swap", "", call_swap),
    COMMAND("Tone", "s", call_tone),
    COMMAND("Mute", "b", call_mute),
    COMMAND("Route", "i", call_route),
    COMMAND("SaveContact", "xss", contact_save),
    COMMAND("DeleteContact", "x", contact_delete),
    COMMAND("SendText", "ss", text_send),
    COMMAND("RetryText", "x", text_retry),
    COMMAND("DeleteText", "x", text_delete),
    COMMAND("SaveDraft", "ss", draft_save),
    COMMAND("ReadConversation", "s", conversation_read),
    COMMAND("DeleteConversation", "s", conversation_delete),
    COMMAND("SeenCalls", "x", log_seen),
    COMMAND("DeleteCall", "x", log_delete),
    SD_BUS_SIGNAL("StatusChanged", PHONE_STATUS, 0),
    SD_BUS_SIGNAL("DetailChanged", PHONE_DETAIL, 0),
    SD_BUS_SIGNAL("CallsChanged", PHONE_CALLS_ALL, 0),
    SD_BUS_SIGNAL("LinkChanged", PHONE_LINK, 0),
    SD_BUS_SIGNAL("TimeChanged", PHONE_TIME, 0),
    SD_BUS_SIGNAL("RecordsChanged", "u", 0),
    SD_BUS_SIGNAL("Event", "iss", 0),
    SD_BUS_VTABLE_END
};

#define SIGNAL_FROM(name) "type='signal',sender='" name "',interface='"
#define OBJECT_EVENT(member) SIGNAL_FROM(MM) DBUS ".ObjectManager',path='" ROOT \
                             "',member='" member "',arg0path='" MODEMS "/'"
#define PROPERTY_EVENT(iface, below) SIGNAL_FROM(MM) PROPERTIES "',member='PropertiesChanged'," \
                                     "path_namespace='" ROOT "/" below "',arg0='" iface "'"
#define EVENT(iface, member) SIGNAL_FROM(MM) iface "',member='" member "'"
static const struct { const char *match; sd_bus_message_handler_t handler; } matches[] = {
    {SIGNAL_FROM(DBUS) DBUS "',path='" BUS_PATH "',member='NameOwnerChanged',arg0='" MM "'", owner},
    {OBJECT_EVENT("InterfacesAdded"), changed},
    {OBJECT_EVENT("InterfacesRemoved"), changed},
    {PROPERTY_EVENT(MODEM, "Modem"), changed},
    {PROPERTY_EVENT(CELL, "Modem"), changed},
    {EVENT(VOICE, "CallAdded"), on_call_added},
    {EVENT(CALL, "StateChanged"), on_call_changed},
    {EVENT(MESSAGING, "Added"), on_text_changed},
    {PROPERTY_EVENT(SMS, "SMS"), on_text_changed},
    {PROPERTY_EVENT(BEARER, "Bearer"), on_link_changed},
    {EVENT(CLOCK, "NetworkTimeChanged"), on_time_changed},
    {SIGNAL_FROM(DBUS) DBUS "',path='" BUS_PATH "',member='NameOwnerChanged',arg0='" DEVICE "'", device_appeared},
    {SIGNAL_FROM(DEVICE) DEVICE "',path='/org/openflip/Device1',member='Changed'", device_changed},
};

static int serve(struct service *s)
{
    if (sd_bus_open_system(&s->bus) < 0 ||
        sd_bus_set_method_call_timeout(s->bus, 2000000) < 0 ||
        sd_bus_add_object_vtable(s->bus, NULL, PHONE_PATH, PHONE, api, s) < 0) return 1;
    for (size_t i = 0; i < sizeof matches / sizeof matches[0]; ++i)
        if (sd_bus_add_match(s->bus, NULL, matches[i].match, matches[i].handler, s) < 0) return 1;
    if (sd_bus_call_method_async(s->bus, NULL, DBUS, BUS_PATH, DBUS, "GetNameOwner",
                                 owner, s, "s", MM) < 0 ||
        sd_bus_request_name(s->bus, PHONE, 0) < 0) return 1;
    for (;;) {
        int r = sd_bus_process(s->bus, NULL);
        if (r < 0 && r != -EINTR) return 1;
        if (records_mend(&s->records)) {
            // Or the phone would miss its calls after the next start.
            records_set(&s->records, "radio", s->radio ? "1" : "0");
            records_changed(s, RECORDS_FILE);
        }
        calls_next(s);
        data_next(s);
        device_update(s);
        if (r) continue;
        int64_t left = calls_deadline(s), retry = data_deadline(s);
        if (retry < left) left = retry;
        if (sd_bus_wait(s->bus, left == INT64_MAX ? UINT64_MAX : left > 0 ? (uint64_t)left * 1000 : 0) < 0)
            return 1;
    }
}

static int self_test(void)
{
    char path[64];
    int offset;
    if (discover("<node/>", path) != 0 ||
        discover("<node><node name='23'/></node>", path) != 1 || strcmp(path, MODEMS "/23") ||
        discover("<node name=\"1\"/><node name=\"2\"/>", path) != UNKNOWN ||
        modem_state(-1) != PHONE_MODEM_FAILED || modem_state(2) != PHONE_MODEM_LOCKED ||
        modem_state(8) != PHONE_MODEM_ENABLED || modem_state(99) != UNKNOWN ||
        sim_state(1, 2) != PHONE_SIM_LOCKED || sim_state(1, 1) != PHONE_SIM_READY ||
        sim_state(UNKNOWN, 1) != UNKNOWN || registration(4) != UNKNOWN || registration(11) != 11 ||
        country("23415") != 234 || country("310260") != 310 || country("") != UNKNOWN ||
        country("234") != UNKNOWN || country("23 15") != UNKNOWN ||
        quality(0, 1) || quality(80, 0) != UNKNOWN || quality(101, 1) != UNKNOWN ||
        !is_code("1234", 4) || is_code("123", 4) || is_code("12345678", 9) || is_code("12a4", 4) ||
        read_time("2027-01-01T10:30:00+05:30", &offset) != 1798779600000 || offset != 330 ||
        read_time("2027-01-01T00:00:00-08", &offset) != 1798790400000 || offset != -480 ||
        read_time("2027-01-01T05:00:00Z", &offset) != 1798779600000 || offset ||
        read_time("", &offset) || read_time("yesterday", &offset)) return 1;
    puts("OPENFLIP_PHONE_SELF_TEST_OK");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--self-test")) return self_test();
    if (argc != 1) return 2;
    static struct service s = {.current = unknown, .emergency = PHONE_EMERGENCY, .told = UNKNOWN, .awake = -1};
    // systemd makes the directory. Its group may read, which is the shell alone.
    const char *state = getenv("STATE_DIRECTORY");
    char file[200] = PHONE_RECORDS, value[2];
    if (state) snprintf(file, sizeof file, "%s/records.db", state);
    umask(027);
    // A phone that can't save anything can still make a call.
    records_open(&s.records, file, true);
    records_texts_unsent(&s.records);
    records_get(&s.records, "radio", value, sizeof value);
    s.radio = *value == '1';
    records_get(&s.records, "data", value, sizeof value);
    s.data = *value == '1';
    records_get(&s.records, "roaming", value, sizeof value);
    s.roaming = *value == '1';
    s.data_state = s.data ? PHONE_DATA_CONNECTING : PHONE_DATA_OFF;
    return serve(&s); // Only ends if the bus does. systemd starts it again.
}
