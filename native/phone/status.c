// OpenFlip's read-only phone status. No libmm-glib or UI dependency.
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <systemd/sd-bus.h>

#define PHONE "org.openflip.Phone1"
#define PATH "/org/openflip/Phone1"
#define DBUS "org.freedesktop.DBus"
#define BUS_PATH "/org/freedesktop/DBus"
#define MM "org.freedesktop.ModemManager1"
#define ROOT "/org/freedesktop/ModemManager1"
#define MODEMS ROOT "/Modem"
#define MODEM MM ".Modem"
#define CELL MODEM ".Modem3gpp"

enum { UNKNOWN = -1, ABSENT, DISABLED, TRANSITION, LOCKED, ENABLED, FAILED };
enum { NO_SIM_OBJECT, SIM_LOCKED, SIM_READY };
struct status { int modem, sim, registration, signal; };
static const struct status unknown = {UNKNOWN, UNKNOWN, UNKNOWN, UNKNOWN};

// MMModemState and MMModemLock numbers are public D-Bus ABI. Never turn
// an unfamiliar state, a PIN2 restriction or a stale sample into readiness.
static int modem_state(int state)
{
    switch (state) {
    case -1: return FAILED;
    case 1: case 4: case 5: return TRANSITION;
    case 2: return LOCKED;
    case 3: return DISABLED;
    case 6: case 7: case 8: case 9: case 10: case 11: return ENABLED;
    default: return UNKNOWN;
    }
}

static int sim_state(int present, unsigned lock)
{
    if (present != 1) return present;
    if (lock == 1) return SIM_READY;
    return lock == 2 || lock == 4 ? SIM_LOCKED : UNKNOWN;
}

static int registration(unsigned code)
{
    // Preserve 3GPP registration distinctions including restricted service.
    return code <= 11 && code != 4 ? (int)code : UNKNOWN;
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

enum stage { DISCOVER, STATE, SIM, LOCK, REGISTRATION, SIGNAL, COMPLETE };
static const char *const properties[] = {
    [STATE] = "State", [SIM] = "Sim", [LOCK] = "UnlockRequired",
    [REGISTRATION] = "RegistrationState", [SIGNAL] = "SignalQuality"
};
struct service {
    sd_bus *bus;
    sd_bus_slot *pending;
    char owner[256], path[64];
    struct status current, next;
    enum stage stage;
    int present;
    bool dirty;
};

#define STATUS(s) ((s)->owner[0] != 0), (s)->current.modem, (s)->current.sim, \
                  (s)->current.registration, (s)->current.signal
static int get_status(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct service *s = data;
    return sd_bus_reply_method_return(m, "biiii", STATUS(s));
}

static const sd_bus_vtable api[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("GetStatus", "", "biiii", get_status, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("StatusChanged", "biiii", 0),
    SD_BUS_VTABLE_END
};

static void publish(struct service *s, struct status value, bool owner_changed)
{
    struct status old = s->current;
    if (!owner_changed && old.modem == value.modem && old.sim == value.sim &&
        old.registration == value.registration && old.signal == value.signal) return;
    s->current = value;
    sd_bus_emit_signal(s->bus, PATH, PHONE, "StatusChanged", "biiii", STATUS(s));
}

static int query(struct service *s, enum stage stage);

static int reply(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct service *s = data;
    s->pending = sd_bus_slot_unref(s->pending);
    enum stage next = s->stage + 1;
    int i, recent;
    unsigned u;
    const char *str;
    if (s->stage == DISCOVER) {
        int found = UNKNOWN;
        if (sd_bus_message_is_method_error(m, SD_BUS_ERROR_UNKNOWN_OBJECT)) found = 0;
        else if (!sd_bus_message_is_method_error(m, NULL) && sd_bus_message_read(m, "s", &str) > 0)
            found = discover(str, s->path);
        if (found != 1) {
            s->next.modem = found == 0 ? ABSENT : UNKNOWN;
            next = COMPLETE;
        }
    } else if (sd_bus_message_is_method_error(m, SD_BUS_ERROR_UNKNOWN_OBJECT) ||
               sd_bus_message_is_method_error(m, SD_BUS_ERROR_NO_REPLY) ||
               sd_bus_message_is_method_error(m, SD_BUS_ERROR_TIMEOUT)) {
        // A vanished or unresponsive modem must not leave stale signal bars.
        s->next = unknown;
        next = COMPLETE;
    } else if (!sd_bus_message_is_method_error(m, NULL)) {
        switch (s->stage) {
        case STATE:
            if (sd_bus_message_read(m, "v", "i", &i) > 0) s->next.modem = modem_state(i);
            break;
        case SIM:
            if (sd_bus_message_read(m, "v", "o", &str) > 0) {
                s->present = strcmp(str, "/") != 0;
                if (!s->present) s->next.sim = NO_SIM_OBJECT;
            }
            break;
        case LOCK:
            if (sd_bus_message_read(m, "v", "u", &u) > 0) s->next.sim = sim_state(s->present, u);
            break;
        case REGISTRATION:
            if (sd_bus_message_read(m, "v", "u", &u) > 0) s->next.registration = registration(u);
            break;
        case SIGNAL:
            if (sd_bus_message_read(m, "v", "(ub)", &u, &recent) > 0) s->next.signal = quality(u, recent);
            break;
        default: break;
        }
    }
    if (next == REGISTRATION && s->next.modem != ENABLED) next = COMPLETE;
    if (next == COMPLETE) {
        if (!s->dirty) publish(s, s->next, false);
        else return query(s, DISCOVER);
        return 0;
    }
    return query(s, next);
}

// One asynchronous call at a time. Calls address the existing unique owner,
// so even a race with shutdown cannot activate ModemManager.
static int query(struct service *s, enum stage stage)
{
    s->stage = stage;
    int r;
    if (stage == DISCOVER) {
        s->dirty = false;
        s->next = unknown;
        s->present = UNKNOWN;
        r = sd_bus_call_method_async(s->bus, &s->pending, s->owner, MODEMS,
            DBUS ".Introspectable", "Introspect", reply, s, "");
    } else {
        r = sd_bus_call_method_async(s->bus, &s->pending, s->owner, s->path,
            DBUS ".Properties", "Get", reply, s, "ss",
            stage == REGISTRATION ? CELL : MODEM, properties[stage]);
    }
    if (r < 0) publish(s, unknown, false);
    return 0;
}

static int owner(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct service *s = data;
    const char *name = "";
    if (sd_bus_message_is_signal(m, DBUS, "NameOwnerChanged")) {
        if (sd_bus_message_skip(m, "ss") < 0 || sd_bus_message_read(m, "s", &name) <= 0) return 0;
    } else if (sd_bus_message_is_method_error(m, NULL) || sd_bus_message_read(m, "s", &name) <= 0)
        return 0;
    if ((*name && *name != ':') || strlen(name) >= sizeof s->owner) return 0;
    s->pending = sd_bus_slot_unref(s->pending);
    strcpy(s->owner, name);
    publish(s, unknown, true);
    return *name ? query(s, DISCOVER) : 0;
}

static int changed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct service *s = data;
    const char *sender = sd_bus_message_get_sender(m);
    if (!sender || !s->owner[0] || strcmp(sender, s->owner)) return 0;
    if (sd_bus_message_is_signal(m, DBUS ".ObjectManager", "InterfacesRemoved")) {
        s->pending = sd_bus_slot_unref(s->pending);
        publish(s, unknown, false);
    }
    if (s->pending) { s->dirty = true; return 0; }
    return query(s, DISCOVER);
}

#define SIGNAL_FROM(name) "type='signal',sender='" name "',interface='"
#define OBJECT_EVENT(member) SIGNAL_FROM(MM) DBUS ".ObjectManager',path='" ROOT \
                             "',member='" member "',arg0path='" MODEMS "/'"
#define PROPERTY_EVENT(iface) SIGNAL_FROM(MM) DBUS ".Properties',member='PropertiesChanged'," \
                              "path_namespace='" MODEMS "',arg0='" iface "'"
static int serve(struct service *s)
{
    if (sd_bus_open_system(&s->bus) < 0 ||
        sd_bus_set_method_call_timeout(s->bus, 2000000) < 0 ||
        sd_bus_add_object_vtable(s->bus, NULL, PATH, PHONE, api, s) < 0 ||
        sd_bus_add_match(s->bus, NULL, SIGNAL_FROM(DBUS) DBUS "',path='" BUS_PATH
                         "',member='NameOwnerChanged',arg0='" MM "'", owner, s) < 0 ||
        sd_bus_add_match(s->bus, NULL, OBJECT_EVENT("InterfacesAdded"), changed, s) < 0 ||
        sd_bus_add_match(s->bus, NULL, OBJECT_EVENT("InterfacesRemoved"), changed, s) < 0 ||
        sd_bus_add_match(s->bus, NULL, PROPERTY_EVENT(MODEM), changed, s) < 0 ||
        sd_bus_add_match(s->bus, NULL, PROPERTY_EVENT(CELL), changed, s) < 0 ||
        sd_bus_call_method_async(s->bus, NULL, DBUS, BUS_PATH, DBUS, "GetNameOwner",
                                 owner, s, "s", MM) < 0 ||
        sd_bus_request_name(s->bus, PHONE, 0) < 0) return 1;
    for (;;) {
        int r = sd_bus_process(s->bus, NULL);
        if (r == -EINTR || r > 0) continue;
        if (r < 0 || sd_bus_wait(s->bus, UINT64_MAX) < 0) return 1;
    }
}

static int self_test(void)
{
    char path[64];
    if (discover("<node/>", path) != 0 ||
        discover("<node><node name='23'/></node>", path) != 1 || strcmp(path, MODEMS "/23") ||
        discover("<node name=\"1\"/><node name=\"2\"/>", path) != UNKNOWN ||
        modem_state(-1) != FAILED || modem_state(2) != LOCKED || modem_state(8) != ENABLED ||
        modem_state(99) != UNKNOWN || sim_state(1, 2) != SIM_LOCKED || sim_state(1, 1) != SIM_READY ||
        sim_state(UNKNOWN, 1) != UNKNOWN || registration(4) != UNKNOWN || registration(11) != 11 ||
        quality(0, 1) || quality(80, 0) != UNKNOWN || quality(101, 1) != UNKNOWN) return 1;
    puts("OPENFLIP_PHONE_SELF_TEST_OK");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--self-test")) return self_test();
    if (argc != 1) return 2;
    struct service s = {.current = unknown};
    int result = serve(&s);
    sd_bus_slot_unref(s.pending);
    sd_bus_flush_close_unref(s.bus);
    return result;
}
