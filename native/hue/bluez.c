// hue.h through BlueZ. Philips doesn't document what a light understands. These
// are facts from other people's notes, listed in docs/hue.md, and none of their
// code. Not tried with a real light yet.
//
// Each light has at most one call under way. When that is answered, work()
// looks at what the light is missing and makes the next one. So while a key is
// held only the latest brightness is sent, and a slow light holds up nobody.
#define _POSIX_C_SOURCE 200809L
#include "hue.h"
#include "platform.h"
#include "text.h"
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <systemd/sd-bus.h>

#define BLUEZ "org.bluez"
#define ADAPTER BLUEZ ".Adapter1"
#define DEVICE BLUEZ ".Device1"
#define CHARACTERISTIC BLUEZ ".GattCharacteristic1"
#define DBUS "org.freedesktop.DBus"
#define AGENT_PATH "/org/openflip/hue"

enum {
    SLOTS = 2 * HUE_LIGHTS,  // The owner's lights and those that a search finds
    IDLE = 300000, LINGER = 15000, SCAN = 30000, REOPEN = 5000, RETRY = 5000, RECONNECT = 1000,
    CALL_S = 15, PAIR_S = 45
};
#define NONE UINT32_MAX // A white light has no colour, and a coloured one no warmth.

// What a light knows about itself, each a characteristic of its own. Lights that
// can't do something leave it out.
enum what { POWER, BRIGHTNESS, WARMTH, COLOUR, NAME, VALUES };
static const char *const uuids[VALUES] = {
    [POWER] = "932c32bd-0002-47a2-835a-a8d455b859dd",      // 0 or 1
    [BRIGHTNESS] = "932c32bd-0003-47a2-835a-a8d455b859dd", // 1 to 254
    [WARMTH] = "932c32bd-0004-47a2-835a-a8d455b859dd",     // 16 bits of mired, lowest byte first
    [COLOUR] = "932c32bd-0005-47a2-835a-a8d455b859dd",     // x and y in 16 bits each, 65535 is 1
    [NAME] = "97fe6561-0003-4f62-86e9-b71ee2da3d22"        // As in the Hue app. Only read, see docs.
};
static const int bytes[VALUES] = {1, 1, 2, 4, 0};
enum { MIRED_DAYLIGHT = 153, MIRED_CANDLE = 454 }; // Every white ambiance light can do these.

struct value {
    char path[88];           // Empty if the light doesn't have it
    bool known, listening, wanted;
    uint32_t is, want;
};
struct light {
    int id;                  // 0 is a free slot
    char address[18], name[HUE_NAME];
    bool known;              // One of the owner's
    bool hue, seen;          // Found to be one, and heard in this search
    bool paired, connected, resolved;
    bool missed, refused;    // Why it isn't connected
    bool flip;               // Switch it over once it says what it is
    bool named;              // Its name in the Hue app was read or isn't wanted
    int64_t retry_at;
    sd_bus_slot *call;
    enum what busy;          // What the call reads or writes
    struct value values[VALUES];
};
static struct {
    sd_bus *bus;
    bool failed, more, changed, loaded, answered;
    int64_t now, until, retry_at;  // In use until then
    char adapter[32];
    bool powered, discovering;
    int64_t scan_until;
    enum hue_adding adding;
    struct light *add;
    struct light lights[SLOTS];
} o;

static bool in_use(void) { return o.now < o.until; }
static bool ready(void) { return o.bus && *o.adapter && o.powered; }

// --- the owner's lights ---
struct saved { char mark[4]; struct { char address[18], name[HUE_NAME]; } lights[HUE_LIGHTS]; };
enum { HEAD = offsetof(struct saved, lights), EACH = (sizeof(struct saved) - HEAD) / HUE_LIGHTS };

static void save(void)
{
    struct saved s = { .mark = {'H', 'U', 'E', '1'} };
    int n = 0;
    for (struct light *l = o.lights; l < o.lights + SLOTS && n < HUE_LIGHTS; ++l) {
        if (!l->known) continue;
        COPY(s.lights[n].address, l->address);
        COPY(s.lights[n++].name, l->name);
    }
    store_save("hue", &s, HEAD + n * EACH);
}

static bool address_good(const char *a)
{
    for (int i = 0; i < 17; ++i)
        if (i % 3 == 2 ? a[i] != ':' : !a[i] || !strchr("0123456789ABCDEF", a[i])) return false;
    return !a[17];
}

static void load(void)
{
    struct saved s;
    if (o.loaded) return;
    o.loaded = true;
    int size = store_load("hue", &s, sizeof s);
    if (size < HEAD || (size - HEAD) % EACH || memcmp(s.mark, "HUE1", 4)) return;
    for (int i = 0; i < (size - HEAD) / EACH; ++i) {
        if (!address_good(s.lights[i].address)) continue;
        s.lights[i].name[HUE_NAME - 1] = 0;
        o.lights[i] = (struct light){ .id = i + 1, .known = true, .hue = true, .named = true };
        COPY(o.lights[i].address, s.lights[i].address);
        COPY(o.lights[i].name, s.lights[i].name);
    }
}

// --- one light ---
static void release(struct light *l)
{
    sd_bus_slot_unref(l->call);
    if (o.add == l) o.add = NULL;
    *l = (struct light){0};
}

static void lost(struct light *l)
{
    // A light that was fine a moment ago is probably still there.
    bool worked = l->values[POWER].known;
    if (l->connected) l->retry_at = o.now + (worked ? RECONNECT : RETRY);
    l->connected = l->resolved = false;
    for (int i = 0; i < VALUES; ++i) l->values[i].known = l->values[i].listening = false;
    o.changed = true;
}

// What a light was asked before isn't done minutes later.
static void drop_wishes(struct light *l)
{
    l->flip = false;
    for (int i = 0; i < VALUES; ++i) l->values[i].wanted = false;
}

static void miss(struct light *l)
{
    drop_wishes(l);
    l->missed = true;
    l->retry_at = o.now + RETRY;
    o.changed = true;
}

static void begin_again(struct light *l)
{
    drop_wishes(l);
    l->missed = l->refused = false;
    l->retry_at = 0;
}

// Every object of a light lies below its device, whose path ends in the address,
// as in /org/bluez/hci0/dev_00_17_88_01_02_03/service0021/char0026.
static bool address_of(const char *path, char out[18])
{
    const char *at = strstr(path, "/dev_");
    if (!at || strlen(at + 5) < 17) return false;
    for (int i = 0; i < 17; ++i) out[i] = (char)(at[5+i] == '_' ? ':' : at[5+i]);
    out[17] = 0;
    return address_good(out);
}

static struct light *find(const char *path)
{
    char address[18];
    if (!address_of(path, address)) return NULL;
    for (struct light *l = o.lights; l < o.lights + SLOTS; ++l)
        if (l->id && !strcmp(l->address, address)) return l;
    return NULL;
}

static struct light *make(const char *path)
{
    struct light *room = NULL;
    char address[18];
    if (!address_of(path, address)) return NULL;
    // A free place, or else that of a light which nobody sees.
    for (struct light *l = o.lights; l < o.lights + SLOTS && (!room || room->id); ++l)
        if (!l->id || (!room && !l->known && !l->seen && l != o.add)) room = l;
    if (!room) return NULL;
    release(room);
    room->id = (int)(room - o.lights) + 1;
    COPY(room->address, address);
    return room;
}

// Has it said everything that the screen shows?
static bool complete(const struct light *l)
{
    for (int i = 0; i < NAME; ++i) if (*l->values[i].path && !l->values[i].known) return false;
    return l->resolved && l->values[POWER].known;
}

static uint32_t shown(const struct light *l, enum what i) { return l->values[i].wanted ? l->values[i].want : l->values[i].is; }

static void want(struct light *l, enum what i, uint32_t value)
{
    l->values[i].want = value;
    l->values[i].wanted = true;
    o.changed = true;
}

// --- calls to BlueZ ---
// A call for a light is the one it waits for. Without a reply function nobody
// waits. BlueZ is never started by this.
static void call(struct light *l, sd_bus_message_handler_t reply, int seconds, const char *path, const char *interface,
                 const char *member, const char *types, ...)
{
    sd_bus_message *m = NULL;
    va_list values;
    va_start(values, types);
    int r = sd_bus_message_new_method_call(o.bus, &m, BLUEZ, path, interface, member);
    if (r >= 0) r = sd_bus_message_appendv(m, types, values);
    if (r >= 0) r = sd_bus_message_set_auto_start(m, false);
    if (r >= 0) r = reply ? sd_bus_call_async(o.bus, l ? &l->call : NULL, m, reply, l, (uint64_t)seconds * 1000000) :
                            sd_bus_send(o.bus, m, NULL);
    va_end(values);
    sd_bus_message_unref(m);
    if (r < 0) o.failed = true;
}
#define tell(...) call(NULL, NULL, 0, __VA_ARGS__)

static const char *device_path(const struct light *l)
{
    static char path[64];
    int n = snprintf(path, sizeof path, "%s/dev_", o.adapter);
    for (const char *a = l->address; *a && n < (int)sizeof path - 1; ++a) path[n++] = *a == ':' ? '_' : *a;
    path[n] = 0;
    return path;
}

// Ends the light's call. Returns the error's name, or NULL if it went well.
static const char *ended(struct light *l, sd_bus_message *m)
{
    l->call = sd_bus_slot_unref(l->call);
    const sd_bus_error *e = sd_bus_message_get_error(m);
    return !e ? NULL : e->name ? e->name : "";
}

// Starts again with a light that is connected but doesn't do what it should.
static void give_up(struct light *l, const char *error)
{
    if (!strcmp(error, BLUEZ ".Error.NotPermitted") || !strcmp(error, BLUEZ ".Error.NotAuthorized")) l->refused = true;
    tell(device_path(l), DEVICE, "Disconnect", "");
    lost(l);
    miss(l);
}

static int on_disconnect(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    ended(data, m);
    lost(data);
    return 0;
}

static int on_connect(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct light *l = data;
    const char *e = ended(l, m);
    if (!e || !strcmp(e, BLUEZ ".Error.AlreadyConnected")) l->connected = true;
    else give_up(l, e); // Also takes back a call that took too long.
    return 0;
}

static void added(struct light *l)
{
    l->known = l->paired = true;
    begin_again(l);
    if (!*l->name) COPY(l->name, "Hue light");
    o.add = NULL;
    o.adding = HUE_ADDED;
    o.changed = true;
    save();
}

static int on_pair(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct light *l = data;
    const char *e = ended(l, m);
    tell("/org/bluez", BLUEZ ".AgentManager1", "UnregisterAgent", "o", AGENT_PATH);
    if (!e || !strcmp(e, BLUEZ ".Error.AlreadyExists")) {
        added(l);
        return 0;
    }
    tell(device_path(l), DEVICE, "Disconnect", "");
    o.add = NULL;
    o.adding = strstr(e, ".Error.Authentication") ? HUE_REFUSED : HUE_FAILED;
    o.changed = true;
    return 0;
}

// --- what a light says ---
static void take(struct light *l, enum what i, const uint8_t *data, size_t size)
{
    struct value *v = &l->values[i];
    if (i == NAME) {
        size_t n = size < HUE_NAME ? size : HUE_NAME - 1;
        char name[HUE_NAME] = {0};
        memcpy(name, data, n);
        if (!*name) return;
        COPY(l->name, name);
        save();
    } else {
        if (size != (size_t)bytes[i]) return;
        uint32_t value = 0;
        for (size_t n = size; n--;) value = value << 8 | data[n];
        bool none = (i == WARMTH && (!value || value == 0xFFFF)) || (i == COLOUR && (!value || value == 0xFFFFFFFF));
        v->is = none ? NONE : value;
    }
    o.changed = true;
}

static bool take_from(sd_bus_message *m, struct light *l, enum what i)
{
    const void *data;
    size_t size;
    if (sd_bus_message_read_array(m, 'y', &data, &size) < 0) return false;
    take(l, i, data, size);
    return true;
}

static int on_listen(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    ended(data, m); // Without it, only changes made elsewhere go unnoticed.
    return 0;
}

static int on_read(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct light *l = data;
    const char *e = ended(l, m);
    if (l->busy == NAME) l->named = true;
    if (!e) take_from(m, l, l->busy);
    else if (l->busy != NAME) {
        give_up(l, e);
        return 0;
    }
    l->values[l->busy].known = true;
    if (l->busy == POWER) {
        l->missed = l->refused = false;
        if (l->flip) want(l, POWER, !shown(l, POWER));
        l->flip = false;
        o.changed = true;
    }
    return 0;
}

static int on_write(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct light *l = data;
    const char *e = ended(l, m);
    if (e) give_up(l, e);
    return 0;
}

static void write_value(struct light *l, enum what i)
{
    struct value *v = &l->values[i];
    uint8_t data[4];
    for (int n = 0; n < bytes[i]; ++n) data[n] = (uint8_t)(v->want >> 8*n);
    v->is = v->want;
    v->wanted = false;
    l->busy = i;
    // A request, unlike a command, is answered. The answer paces a held key.
    sd_bus_message *m = NULL;
    int r = sd_bus_message_new_method_call(o.bus, &m, BLUEZ, v->path, CHARACTERISTIC, "WriteValue");
    if (r >= 0) r = sd_bus_message_append_array(m, 'y', data, (size_t)bytes[i]);
    if (r >= 0) r = sd_bus_message_append(m, "a{sv}", 1, "type", "s", "request");
    if (r >= 0) r = sd_bus_call_async(o.bus, &l->call, m, on_write, l, CALL_S * 1000000ULL);
    sd_bus_message_unref(m);
    if (r < 0) o.failed = true;
}

static void read_value(struct light *l, enum what i)
{
    l->busy = i;
    call(l, on_read, CALL_S, l->values[i].path, CHARACTERISTIC, "ReadValue", "a{sv}", 0);
}

static void work(struct light *l)
{
    if (!l->id || l->call || !ready()) return;
    if (l == o.add) {
        // The agent only has to exist. Nobody can type a code on a light.
        tell("/org/bluez", BLUEZ ".AgentManager1", "RegisterAgent", "os", AGENT_PATH, "NoInputNoOutput");
        call(l, on_pair, PAIR_S, device_path(l), DEVICE, "Pair", "");
        return;
    }
    if (!l->known) return;
    if (!in_use()) {
        if (l->connected) call(l, on_disconnect, CALL_S, device_path(l), DEVICE, "Disconnect", "");
        return;
    }
    if (!l->paired) return;
    if (!l->connected) {
        // A search and a new light have the radio to themselves.
        if (l->refused || o.now < l->retry_at || o.scan_until || o.add) return;
        call(l, on_connect, CALL_S, device_path(l), DEVICE, "Connect", "");
        return;
    }
    if (!l->resolved) return;
    struct value *v = l->values;
    if (!*v[POWER].path) give_up(l, "");
    else if (!v[POWER].known) read_value(l, POWER);
    else {
        for (int i = 0; i < NAME; ++i) {
            if (!v[i].wanted) continue;
            if (*v[i].path) {
                write_value(l, i);
                return;
            }
            v[i].wanted = false;
        }
        for (int i = 0; i < VALUES; ++i) {
            if (!*v[i].path || v[i].known || (i == NAME && l->named)) continue;
            read_value(l, i);
            return;
        }
        for (int i = 0; i < NAME; ++i) {
            if (!*v[i].path || v[i].listening) continue;
            v[i].listening = true;
            call(l, on_listen, CALL_S, v[i].path, CHARACTERISTIC, "StartNotify", "");
            return;
        }
    }
}

// --- what BlueZ says ---
// Reads a value of this type, or steps over another one.
static bool get(sd_bus_message *m, const char *type, void *out)
{
    if (sd_bus_message_read(m, "v", type, out) > 0) return true;
    sd_bus_message_skip(m, "v");
    return false;
}

// UUIDs is a list of them and ServiceData has one for each piece of data.
static bool has_hue(sd_bus_message *m, bool list)
{
    bool found = false;
    const char *uuid;
    if (sd_bus_message_enter_container(m, 'v', list ? "as" : "a{sv}") <= 0) {
        sd_bus_message_skip(m, "v");
        return false;
    }
    sd_bus_message_enter_container(m, 'a', list ? "s" : "{sv}");
    while (list ? sd_bus_message_read(m, "s", &uuid) > 0 : sd_bus_message_enter_container(m, 'e', "sv") > 0) {
        if (!list && sd_bus_message_read(m, "s", &uuid) <= 0) break;
        // Registered to Philips Lighting, now Signify, for setting up their lights.
        found |= !strcmp(uuid, "0000fe0f-0000-1000-8000-00805f9b34fb");
        if (list) continue;
        sd_bus_message_skip(m, "v");
        sd_bus_message_exit_container(m);
    }
    sd_bus_message_exit_container(m);
    sd_bus_message_exit_container(m);
    return found;
}

static void device_property(struct light *l, const char *name, sd_bus_message *m)
{
    int yes;
    int16_t rssi;
    const char *text;
    if (!strcmp(name, "UUIDs") || !strcmp(name, "ServiceData")) l->hue |= has_hue(m, *name == 'U');
    else if (!strcmp(name, "RSSI")) {
        // Sent again and again during a search
        if (!get(m, "n", &rssi) || !o.discovering || l->seen) return;
        l->seen = true;
    } else if (!strcmp(name, "Name")) {
        if (get(m, "s", &text) && !l->known) COPY(l->name, text);
    } else if (!strcmp(name, "Paired")) {
        if (get(m, "b", &yes)) l->paired = yes;
    } else if (!strcmp(name, "ServicesResolved")) {
        if (get(m, "b", &yes)) l->resolved = yes;
    } else if (!strcmp(name, "Connected")) {
        if (!get(m, "b", &yes)) return;
        if (!yes && l->connected && !l->values[POWER].known) miss(l);
        if (yes) l->connected = true;
        else lost(l);
    } else {
        sd_bus_message_skip(m, "v");
        return;
    }
    o.changed = true;
}

static void characteristic_property(struct light *l, const char *path, const char *name, sd_bus_message *m)
{
    const char *uuid;
    if (!strcmp(name, "UUID") && get(m, "s", &uuid)) {
        for (int i = 0; i < VALUES; ++i) if (!strcmp(uuid, uuids[i])) COPY(l->values[i].path, path);
    } else if (!strcmp(name, "Value")) {
        sd_bus_message_enter_container(m, 'v', "ay");
        for (int i = 0; i < NAME; ++i) {
            struct value *v = &l->values[i];
            // While the owner changes it, older values come back. Leave them out.
            if (!v->known || v->wanted || (l->call && l->busy == (enum what)i) || strcmp(v->path, path)) continue;
            take_from(m, l, i);
            sd_bus_message_exit_container(m);
            return;
        }
        sd_bus_message_skip(m, "ay");
        sd_bus_message_exit_container(m);
    } else if (strcmp(name, "UUID")) sd_bus_message_skip(m, "v");
}

static void adapter_property(const char *name, sd_bus_message *m)
{
    int yes;
    if (strcmp(name, "Powered")) sd_bus_message_skip(m, "v");
    else if (get(m, "b", &yes) && o.powered != yes) {
        o.powered = yes;
        o.discovering = false;
        o.scan_until = 0;
        for (struct light *l = o.lights; l < o.lights + SLOTS; ++l) {
            if (!yes) lost(l);
            if (!yes) drop_wishes(l);
            l->missed = false;
            l->retry_at = 0;
        }
        o.changed = true;
    }
}

static void read_properties(sd_bus_message *m, const char *path, const char *interface)
{
    bool adapter = !strcmp(interface, ADAPTER), device = !strcmp(interface, DEVICE);
    bool characteristic = !strcmp(interface, CHARACTERISTIC);
    if (adapter && !*o.adapter) COPY(o.adapter, path);
    adapter = adapter && !strcmp(path, o.adapter);
    struct light *l = device || characteristic ? find(path) : NULL;
    bool changed = o.changed;
    if (device && !l) l = make(path);
    if (!adapter && !l) {
        sd_bus_message_skip(m, "a{sv}");
        return;
    }
    const char *name;
    sd_bus_message_enter_container(m, 'a', "{sv}");
    while (sd_bus_message_enter_container(m, 'e', "sv") > 0 && sd_bus_message_read(m, "s", &name) > 0) {
        if (adapter) adapter_property(name, m);
        else if (device) device_property(l, name, m);
        else characteristic_property(l, path, name, m);
        sd_bus_message_exit_container(m);
    }
    sd_bus_message_exit_container(m);
    if (device && !l->hue && !l->known) { // Somebody's headphones
        release(l);
        o.changed = changed;
    }
}

static void read_object(sd_bus_message *m)
{
    const char *path, *interface;
    if (sd_bus_message_read(m, "o", &path) <= 0) return;
    sd_bus_message_enter_container(m, 'a', "{sa{sv}}");
    while (sd_bus_message_enter_container(m, 'e', "sa{sv}") > 0 && sd_bus_message_read(m, "s", &interface) > 0) {
        read_properties(m, path, interface);
        sd_bus_message_exit_container(m);
    }
    sd_bus_message_exit_container(m);
}

static void forget_bluez(void)
{
    *o.adapter = 0;
    o.powered = o.discovering = false;
    o.scan_until = 0;
    if (o.add) o.adding = HUE_FAILED;
    o.add = NULL;
    o.changed = true;
    for (struct light *l = o.lights; l < o.lights + SLOTS; ++l) {
        if (!l->known) {
            release(l);
            continue;
        }
        l->call = sd_bus_slot_unref(l->call);
        lost(l);
        l->paired = false;
        for (int i = 0; i < VALUES; ++i) *l->values[i].path = 0;
    }
}

static int on_objects(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    o.answered = o.changed = true;
    if (sd_bus_message_is_method_error(m, NULL)) return 0; // BlueZ doesn't run.
    sd_bus_message_enter_container(m, 'a', "{oa{sa{sv}}}");
    while (sd_bus_message_enter_container(m, 'e', "oa{sa{sv}}") > 0) {
        read_object(m);
        sd_bus_message_exit_container(m);
    }
    return 0;
}

static int on_added(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    read_object(m);
    return 0;
}

static int on_removed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *path, *interface;
    if (sd_bus_message_read(m, "o", &path) <= 0) return 0;
    struct light *l = find(path);
    sd_bus_message_enter_container(m, 'a', "s");
    while (sd_bus_message_read(m, "s", &interface) > 0) {
        if (!strcmp(interface, ADAPTER) && !strcmp(path, o.adapter)) forget_bluez();
        else if (l && !strcmp(interface, CHARACTERISTIC)) {
            for (int i = 0; i < VALUES; ++i) if (!strcmp(l->values[i].path, path)) *l->values[i].path = 0;
        } else if (l && !strcmp(interface, DEVICE)) {
            l->paired = false;
            lost(l);
            if (!l->known && l != o.add) release(l);
            o.changed = true;
        }
    }
    return 0;
}

static int on_properties(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *interface;
    if (sd_bus_message_read(m, "s", &interface) > 0) read_properties(m, sd_bus_message_get_path(m), interface);
    return 0;
}

static void look(void)
{
    call(NULL, on_objects, CALL_S, "/", DBUS ".ObjectManager", "GetManagedObjects", "");
}

static int on_owner(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *owner;
    if (sd_bus_message_skip(m, "ss") < 0 || sd_bus_message_read(m, "s", &owner) <= 0) return 0;
    forget_bluez();
    if (*owner) look();
    return 0;
}

// Only asked about the light that is being added. There is no code to compare.
static int on_confirm(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data;
    const char *path;
    if (sd_bus_message_read(m, "o", &path) > 0 && o.add && find(path) == o.add) return sd_bus_reply_method_return(m, "");
    return sd_bus_error_set(error, BLUEZ ".Error.Rejected", NULL);
}
static int on_notice(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    return sd_bus_reply_method_return(m, "");
}
static const sd_bus_vtable agent[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("RequestConfirmation", "ou", "", on_confirm, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestAuthorization", "o", "", on_confirm, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Cancel", "", "", on_notice, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Release", "", "", on_notice, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END
};

// --- the connection ---
static void disconnect(void)
{
    forget_bluez();
    o.bus = sd_bus_close_unref(o.bus);
    o.failed = o.more = o.answered = false;
    o.retry_at = o.now + REOPEN;
}

static bool connect(void)
{
    static const struct { const char *match; sd_bus_message_handler_t handler; } matches[] = {
        {"type='signal',sender='" BLUEZ "',interface='" DBUS ".ObjectManager',member='InterfacesAdded'", on_added},
        {"type='signal',sender='" BLUEZ "',interface='" DBUS ".ObjectManager',member='InterfacesRemoved'", on_removed},
        {"type='signal',sender='" BLUEZ "',interface='" DBUS ".Properties',member='PropertiesChanged'", on_properties},
        {"type='signal',sender='" DBUS "',interface='" DBUS "',member='NameOwnerChanged',arg0='" BLUEZ "'", on_owner},
    };
    if (sd_bus_open_system(&o.bus) < 0 ||
        sd_bus_add_object_vtable(o.bus, NULL, AGENT_PATH, BLUEZ ".Agent1", agent, NULL) < 0) return false;
    for (size_t i = 0; i < sizeof matches / sizeof matches[0]; ++i)
        if (sd_bus_add_match_async(o.bus, NULL, matches[i].match, matches[i].handler, NULL, NULL) < 0) return false;
    look();
    return !o.failed;
}

static void dispatch(void)
{
    if (!o.bus) {
        if (o.now < o.retry_at) return;
        if (!connect()) {
            disconnect();
            o.answered = o.changed = true; // That is, no Bluetooth.
            return;
        }
    }
    o.more = false;
    for (int i = 0; i < 16; ++i) {
        int r = sd_bus_process(o.bus, NULL);
        if (o.failed || (r < 0 && r != -EINTR)) {
            disconnect();
            return;
        }
        if (!r) return;
    }
    o.more = true;
}

static int on_discovery(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    if (!sd_bus_message_is_method_error(m, NULL)) return 0;
    o.discovering = false;
    o.scan_until = 0;
    o.changed = true;
    return 0;
}

// BlueZ could look for the service by itself, but only among the services that a
// device lists. Lights were seen to send theirs as service data instead, so
// this takes every low energy device and picks the lights out.
static void search(void)
{
    if (o.scan_until && (o.now >= o.scan_until || !in_use())) {
        o.scan_until = 0;
        o.changed = true;
    }
    if (!ready() || o.discovering == (o.scan_until != 0)) return;
    o.discovering = !o.discovering;
    if (!o.discovering) {
        tell(o.adapter, ADAPTER, "StopDiscovery", "");
        return;
    }
    tell(o.adapter, ADAPTER, "SetDiscoveryFilter", "a{sv}", 2, "Transport", "s", "le", "DuplicateData", "b", 0);
    call(NULL, on_discovery, CALL_S, o.adapter, ADAPTER, "StartDiscovery", "");
}

static bool finished(void)
{
    for (struct light *l = o.lights; l < o.lights + SLOTS; ++l)
        if (l->call || (l->known && l->connected)) return false;
    return !o.add && !(sd_bus_get_events(o.bus) & POLLOUT); // Nothing left to send
}

bool hue_update(int64_t now)
{
    o.now = now;
    if (o.bus || in_use()) {
        dispatch();
        if (o.bus) search();
        for (struct light *l = o.lights; o.bus && l < o.lights + SLOTS; ++l) work(l);
        if (o.bus && (o.failed || (!in_use() && finished()))) {
            disconnect();
            if (!in_use()) o.retry_at = 0;
        }
    }
    bool changed = o.changed;
    o.changed = false;
    return changed;
}

int hue_wait(struct pollfd *peer, int timeout, int64_t now)
{
    *peer = (struct pollfd){.fd = -1};
    if (o.more || o.changed) return 0;
    if (!o.bus && now >= o.until) return timeout;
    int64_t due = INT64_MAX;
    if (!o.bus) due = o.retry_at;
    else {
        uint64_t until;
        int fd = sd_bus_get_fd(o.bus), events = sd_bus_get_events(o.bus);
        if (fd < 0 || events < 0 || sd_bus_get_timeout(o.bus, &until) < 0) {
            disconnect();
            return 0;
        }
        *peer = (struct pollfd){.fd = fd, .events = (short)events};
        if (until != UINT64_MAX) due = (int64_t)((until + 999) / 1000);
        if (now < o.until && o.until < due) due = o.until;
        if (o.scan_until && o.scan_until < due) due = o.scan_until;
        for (struct light *l = o.lights; l < o.lights + SLOTS; ++l)
            if (l->known && l->paired && !l->connected && !l->call && l->retry_at > now && l->retry_at < due) due = l->retry_at;
    }
    if (due == INT64_MAX) return timeout;
    int64_t left = due > now ? due - now : 0;
    return timeout < 0 || left < timeout ? (int)(left < INT_MAX ? left : INT_MAX) : timeout;
}

// --- hue.h ---
enum hue_bluetooth hue_bluetooth(void)
{
    return !o.answered ? HUE_STARTING : !*o.adapter ? HUE_ABSENT : o.powered ? HUE_READY : HUE_OFF;
}

void hue_open(void)
{
    load();
    if (!in_use())
        for (struct light *l = o.lights; l < o.lights + SLOTS; ++l) begin_again(l);
    o.until = o.now + IDLE;
}

void hue_close(void)
{
    hue_scan(false);
    if (in_use()) o.until = o.now + LINGER;
}

static int scaled(uint32_t value, int from, int to, int low, int high)
{
    int v = value < (uint32_t)from ? from : value > (uint32_t)to ? to : (int)value;
    return low + ((v - from) * (high - low) + (to - from)/2) / (to - from);
}

int hue_lights(struct hue_light out[HUE_LIGHTS])
{
    int n = 0;
    for (struct light *l = o.lights; l < o.lights + SLOTS && n < HUE_LIGHTS; ++l) {
        if (!l->known) continue;
        struct hue_light *h = &out[n++];
        const struct value *v = l->values;
        uint32_t colour = shown(l, COLOUR), warmth = shown(l, WARMTH);
        *h = (struct hue_light){ .id = l->id, .on = shown(l, POWER), .dims = *v[BRIGHTNESS].path,
                                 .warms = *v[WARMTH].path, .colours = *v[COLOUR].path };
        COPY(h->name, l->name);
        h->state = l->refused || (ready() && !l->paired) ? HUE_UNPAIRED : l->missed ? HUE_AWAY :
                   complete(l) ? HUE_CONNECTED : HUE_CONNECTING;
        h->brightness = scaled(shown(l, BRIGHTNESS), 1, 254, 1, 100);
        h->warmth = warmth == NONE ? 50 : scaled(warmth, MIRED_DAYLIGHT, MIRED_CANDLE, 0, 100);
        if (h->colours && colour && colour != NONE && (!h->warms || warmth == NONE))
            h->colour = (struct hue_colour){scaled(colour & 0xFFFF, 0, 65535, 0, 10000),
                                            scaled(colour >> 16, 0, 65535, 0, 10000)};
    }
    return n;
}

// The next light that a command is for. One that is still connecting gets it
// then, unless it's known that it can't do this.
static struct light *target(int id, enum what i, struct light *after)
{
    for (struct light *l = after ? after + 1 : o.lights; l < o.lights + SLOTS; ++l)
        if (l->known && (!id || l->id == id) && !l->missed && !l->refused && (l->paired || !ready()) &&
            (*l->values[i].path || !l->values[POWER].known)) return l;
    return NULL;
}

void hue_toggle(int id)
{
    bool any = false;
    for (struct light *l = NULL; (l = target(id, POWER, l));) any |= shown(l, POWER);
    for (struct light *l = NULL; (l = target(id, POWER, l));) {
        if (!id || l->values[POWER].known) want(l, POWER, !any);
        else l->flip = !l->flip;
    }
}

static void light_up(struct light *l)
{
    if (!l->values[POWER].known || !shown(l, POWER)) want(l, POWER, 1);
}

void hue_brightness(int id, int percent)
{
    for (struct light *l = NULL; (l = target(id, BRIGHTNESS, l));) {
        light_up(l);
        want(l, BRIGHTNESS, (uint32_t)scaled((uint32_t)percent, 1, 100, 1, 254));
    }
}

void hue_warmth(int id, int warmth)
{
    for (struct light *l = NULL; (l = target(id, WARMTH, l));) {
        light_up(l);
        want(l, WARMTH, (uint32_t)scaled((uint32_t)warmth, 0, 100, MIRED_DAYLIGHT, MIRED_CANDLE));
        l->values[COLOUR].wanted = false;
        l->values[COLOUR].is = NONE;
    }
}

void hue_colour(int id, struct hue_colour colour)
{
    for (struct light *l = NULL; (l = target(id, COLOUR, l));) {
        light_up(l);
        want(l, COLOUR, (uint32_t)scaled((uint32_t)colour.y, 0, 10000, 0, 65535) << 16 |
                        (uint32_t)scaled((uint32_t)colour.x, 0, 10000, 0, 65535));
        l->values[WARMTH].wanted = false;
        l->values[WARMTH].is = NONE;
    }
}

void hue_rename(int id, const char *name)
{
    for (struct light *l = o.lights; l < o.lights + SLOTS; ++l) {
        if (!l->known || l->id != id) continue;
        COPY(l->name, name);
        l->named = o.changed = true;
        save();
    }
}

void hue_forget(int id)
{
    for (struct light *l = o.lights; l < o.lights + SLOTS; ++l) {
        if (!l->known || l->id != id) continue;
        if (ready()) tell(o.adapter, ADAPTER, "RemoveDevice", "o", device_path(l));
        release(l);
        o.changed = true;
        save();
    }
}

void hue_scan(bool on)
{
    if (!on) {
        o.scan_until = 0;
        return;
    }
    if (o.add) return;
    o.adding = HUE_IDLE;
    o.scan_until = o.now + SCAN;
    for (struct light *l = o.lights; l < o.lights + SLOTS; ++l) {
        l->seen = false;
        // The old pairing would only be in the way of a new one.
        if (l->known && l->refused && ready()) tell(o.adapter, ADAPTER, "RemoveDevice", "o", device_path(l));
    }
}

bool hue_scanning(void) { return o.scan_until != 0; }

int hue_found(struct hue_light out[HUE_LIGHTS])
{
    int n = 0;
    for (struct light *l = o.lights; l < o.lights + SLOTS && n < HUE_LIGHTS; ++l) {
        if (!l->id || !l->hue || !l->seen || (l->known && l->paired)) continue;
        out[n] = (struct hue_light){ .id = l->id };
        COPY(out[n++].name, *l->name ? l->name : "Hue light");
    }
    return n;
}

void hue_add(int id)
{
    struct hue_light all[HUE_LIGHTS];
    if (o.add || id < 1 || id > SLOTS) return;
    struct light *l = &o.lights[id-1];
    if (!l->id || (!l->known && hue_lights(all) == HUE_LIGHTS)) return;
    o.scan_until = 0;
    o.add = l;
    o.adding = HUE_ADDING;
    o.changed = true;
}

enum hue_adding hue_adding(void) { return o.adding; }
