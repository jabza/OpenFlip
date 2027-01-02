/* One asynchronous connection to openflip-device. Only the service touches
 * hardware. A lost service reads as unknown until the next one answers. */
#define _POSIX_C_SOURCE 200809L
#include "client.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <systemd/sd-bus.h>
#include <time.h>

#define DEVICE "org.openflip.Device1"
#define PATH "/org/openflip/Device1"
#define DBUS "org.freedesktop.DBus"
#define BUS_PATH "/org/freedesktop/DBus"
#define OWNER_MATCH "type='signal',sender='" DBUS "',interface='" DBUS "',path='" BUS_PATH \
                    "',member='NameOwnerChanged',arg0='" DEVICE "'"
#define DEVICE_MATCH "type='signal',sender='" DEVICE "',interface='" DEVICE "',path='" PATH "'"

enum { LIST = 64, RETRY_MAX = 64 };

/* Every integer of struct device_state and the range it may have. */
#define AT(field) #field, offsetof(struct device_state, field)
#define AT_INDEX(key, field, i) key, offsetof(struct device_state, field) + (i) * sizeof(int)
static const struct { const char *key; size_t at; int min, max; } fields[] = {
    {AT(battery), 0, 100}, {AT(charging), 0, 1}, {AT(full), 0, 1},
    {AT(battery_low), 0, 1}, {AT(battery_critical), 0, 1}, {AT(battery_empty), 0, 1},
    {AT(battery_deci_c), -1000, 2000}, {AT(brightness), 1, 14},
    {AT(keypad_light), 0, 1}, {AT(torch), 0, 1},
    {AT_INDEX("volume_media", volume, DEVICE_MEDIA), 0, 100},
    {AT_INDEX("volume_ring", volume, DEVICE_RING), 0, 100},
    {AT_INDEX("volume_call", volume, DEVICE_CALL), 0, 100},
    {AT(route), 0, DEVICE_BLUETOOTH}, {AT(headset), 0, 1}, {AT(bluetooth_audio), 0, 1},
    {AT(mic_mute), 0, 1}, {AT(call_audio), 0, 1},
    {AT_INDEX("radio_wifi", radio, DEVICE_WIFI), 0, 1},
    {AT_INDEX("radio_bluetooth", radio, DEVICE_BT), 0, 1},
    {AT_INDEX("radio_cellular", radio, DEVICE_CELLULAR), 0, 1},
    {AT_INDEX("radio_flight", radio, DEVICE_FLIGHT), 0, 1},
    {AT_INDEX("radio_hotspot", radio, DEVICE_HOTSPOT), 0, 1},
    {AT(wifi), 0, DEVICE_FAILED}, {AT(bluetooth), 0, DEVICE_FAILED},
    {AT(cellular), 0, DEVICE_FAILED}, {AT(hotspot), 0, DEVICE_FAILED},
    {AT(wifi_signal), 0, 100}, {AT(card), 0, 1}, {AT(card_free_mb), 0, INT_MAX},
    {AT(card_mb), 0, INT_MAX}, {AT(data_free_mb), 0, INT_MAX}, {AT(data_mb), 0, INT_MAX},
    {AT(wake_reason), 0, INT_MAX}, {AT(vpn), 0, DEVICE_FAILED}, {AT(location), 0, DEVICE_FAILED},
    {AT(charge_stop), 0, 2}, {AT(location_lookup), 0, 1},
};
enum { FIELDS = sizeof fields / sizeof *fields };

static const struct { const char *key; size_t at, size; } texts[] = {
    {AT(wifi_name), sizeof ((struct device_state *)0)->wifi_name},
    {AT(vpn_name), sizeof ((struct device_state *)0)->vpn_name},
};
enum { TEXTS = sizeof texts / sizeof *texts };

/* A list is fetched once somebody has read it, and again after a signal as
 * long as they keep reading it. Nobody pays for a page that is closed. */
struct list { bool wanted, stale; sd_bus_slot *pending; size_t count; };

struct device_client {
    sd_bus *bus;
    sd_bus_slot *pending;
    char owner[256];
    struct device_state value;
    uint64_t retry_at;
    unsigned retry_s;
    bool failed, more, lists_changed;
    int64_t wake_at;            /* repeated to a restarted service */
    bool locating;              /* as is this */
    struct list wifi, bluetooth, vpn, place; /* place: a list of one */
    struct device_wifi networks[LIST];
    struct device_bluetooth peers[LIST];
    struct device_vpn tunnels[LIST];
    struct device_position position;
};

static uint64_t now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

static int *field(struct device_state *s, unsigned i)
{
    return (int *)(void *)((char *)s + fields[i].at);
}

static bool same(struct device_state *a, struct device_state *b)
{
    if (a->connected != b->connected) return false;
    for (unsigned i = 0; i < TEXTS; ++i)
        if (strcmp((char *)a + texts[i].at, (char *)b + texts[i].at)) return false;
    for (unsigned i = 0; i < FIELDS; ++i)
        if (*field(a, i) != *field(b, i)) return false;
    return true;
}

/* Never cut a UTF-8 sequence in half. */
static void copy_text(char *out, size_t size, const char *text)
{
    size_t n = strlen(text);
    if (n >= size) {
        n = size - 1;
        while (n && ((unsigned char)text[n] & 0xc0) == 0x80) --n;
    }
    memcpy(out, text, n);
    memset(out + n, 0, size - n);
}

/* Keys and types this build does not know are skipped. */
static int apply(sd_bus_message *m, struct device_state *s)
{
    int rc = sd_bus_message_enter_container(m, 'a', "{sv}");
    if (rc < 0) return rc;
    while ((rc = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        const char *key, *type, *text;
        int value;
        if ((rc = sd_bus_message_read(m, "s", &key)) < 0 ||
            (rc = sd_bus_message_peek_type(m, NULL, &type)) < 0) return rc;
        if (!strcmp(type, "i")) {
            if ((rc = sd_bus_message_read(m, "v", "i", &value)) < 0) return rc;
            for (unsigned i = 0; i < FIELDS; ++i)
                if (!strcmp(key, fields[i].key))
                    *field(s, i) = value < fields[i].min || value > fields[i].max ?
                                   DEVICE_UNKNOWN : value;
        } else if (!strcmp(type, "s")) {
            if ((rc = sd_bus_message_read(m, "v", "s", &text)) < 0) return rc;
            for (unsigned i = 0; i < TEXTS; ++i)
                if (!strcmp(key, texts[i].key)) copy_text((char *)s + texts[i].at, texts[i].size, text);
        } else if ((rc = sd_bus_message_skip(m, "v")) < 0) return rc;
        if ((rc = sd_bus_message_exit_container(m)) < 0) return rc;
    }
    return rc < 0 ? rc : sd_bus_message_exit_container(m);
}

static bool from_owner(struct device_client *c, sd_bus_message *m)
{
    const char *sender = sd_bus_message_get_sender(m);
    return sender && c->owner[0] && !strcmp(sender, c->owner);
}

static int networks(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct device_client *c = data;
    struct device_wifi list[LIST] = {0};
    size_t n = 0;
    c->wifi.pending = sd_bus_slot_unref(c->wifi.pending);
    if (!from_owner(c, m) || sd_bus_message_is_method_error(m, NULL) > 0 ||
        sd_bus_message_enter_container(m, 'a', "(subbb)") < 0) return 0;
    const char *name;
    uint32_t strength;
    int secured, saved, joined;
    while (n < LIST && sd_bus_message_read(m, "(subbb)", &name, &strength, &secured, &saved, &joined) > 0) {
        copy_text(list[n].name, sizeof list[n].name, name);
        list[n].signal = strength > 100 ? 100 : (int)strength;
        list[n].secured = secured;
        list[n].saved = saved;
        list[n++].joined = joined;
    }
    memcpy(c->networks, list, sizeof list);
    c->wifi.count = n;
    c->lists_changed = true;
    return 0;
}

static int peers(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct device_client *c = data;
    struct device_bluetooth list[LIST] = {0};
    size_t n = 0;
    c->bluetooth.pending = sd_bus_slot_unref(c->bluetooth.pending);
    if (!from_owner(c, m) || sd_bus_message_is_method_error(m, NULL) > 0 ||
        sd_bus_message_enter_container(m, 'a', "(ssbbb)") < 0) return 0;
    const char *address, *name;
    int paired, connected, audio;
    while (n < LIST && sd_bus_message_read(m, "(ssbbb)", &address, &name, &paired, &connected, &audio) > 0) {
        if (strlen(address) != sizeof list[n].address - 1) continue;
        copy_text(list[n].address, sizeof list[n].address, address);
        copy_text(list[n].name, sizeof list[n].name, name);
        list[n].paired = paired;
        list[n].connected = connected;
        list[n++].audio = audio;
    }
    memcpy(c->peers, list, sizeof list);
    c->bluetooth.count = n;
    c->lists_changed = true;
    return 0;
}

static int tunnels(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct device_client *c = data;
    size_t n = 0;
    const char *name;
    int on;
    c->vpn.pending = sd_bus_slot_unref(c->vpn.pending);
    if (!from_owner(c, m) || sd_bus_message_is_method_error(m, NULL) > 0 ||
        sd_bus_message_enter_container(m, 'a', "(sb)") < 0) return 0;
    while (n < LIST && sd_bus_message_read(m, "(sb)", &name, &on) > 0) {
        copy_text(c->tunnels[n].name, sizeof c->tunnels[n].name, name);
        c->tunnels[n++].on = on;
    }
    c->vpn.count = n;
    c->lists_changed = true;
    return 0;
}

static int place(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct device_client *c = data;
    struct device_position p = {0};
    int valid;
    c->place.pending = sd_bus_slot_unref(c->place.pending);
    if (!c->locating || !from_owner(c, m) || sd_bus_message_is_method_error(m, NULL) > 0 ||
        sd_bus_message_read(m, "bdddx", &valid, &p.latitude, &p.longitude, &p.accuracy, &p.time) <= 0) return 0;
    c->position = p;
    c->place.count = valid;
    c->lists_changed = true;
    return 0;
}

/* Never request activation: systemd starts the service, a client never does. */
static int call(struct device_client *c, sd_bus_slot **slot, const char *member,
                sd_bus_message_handler_t reply)
{
    sd_bus_message *m = NULL;
    int rc = sd_bus_message_new_method_call(c->bus, &m, c->owner, PATH, DEVICE, member);
    if (rc >= 0) rc = sd_bus_message_set_auto_start(m, false);
    if (rc >= 0) rc = sd_bus_call_async(c->bus, slot, m, reply, c, 0);
    sd_bus_message_unref(m);
    return rc;
}

static void fetch(struct device_client *c, struct list *list, const char *member,
                  sd_bus_message_handler_t reply)
{
    if (!c->value.connected || list->pending) return;
    list->stale = list->wanted = false;
    if (call(c, &list->pending, member, reply) < 0) c->failed = true;
}

static int event(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct device_client *c = data;
    if (!from_owner(c, m)) return 0;
    if (sd_bus_message_is_signal(m, DEVICE, "Changed") > 0) {
        /* A change before the first full answer is part of that answer. */
        if (c->value.connected && apply(m, &c->value) < 0) c->failed = true;
    } else if (sd_bus_message_is_signal(m, DEVICE, "WifiNetworksChanged") > 0) {
        c->wifi.stale = true;
        if (c->wifi.wanted) fetch(c, &c->wifi, "WifiNetworks", networks);
    } else if (sd_bus_message_is_signal(m, DEVICE, "BluetoothDevicesChanged") > 0) {
        c->bluetooth.stale = true;
        if (c->bluetooth.wanted) fetch(c, &c->bluetooth, "BluetoothDevices", peers);
    } else if (sd_bus_message_is_signal(m, DEVICE, "VpnChanged") > 0) {
        c->vpn.stale = true;
        if (c->vpn.wanted) fetch(c, &c->vpn, "VpnList", tunnels);
    } else if (c->locating && sd_bus_message_is_signal(m, DEVICE, "PositionChanged") > 0) {
        c->place.stale = true;
        if (c->place.wanted) fetch(c, &c->place, "Position", place);
    }
    return 0;
}

static bool request(struct device_client *c, const char *member, const char *types, ...)
{
    if (!c || !c->bus || !c->value.connected) return false;
    sd_bus_message *m = NULL;
    va_list args;
    va_start(args, types);
    bool sent = sd_bus_message_new_method_call(c->bus, &m, c->owner, PATH, DEVICE, member) >= 0 &&
                sd_bus_message_sensitive(m) >= 0 &&     /* some carry a password */
                sd_bus_message_set_auto_start(m, false) >= 0 &&
                sd_bus_message_set_expect_reply(m, false) >= 0 &&
                (!types || sd_bus_message_appendv(m, types, args) >= 0) &&
                sd_bus_send(c->bus, m, NULL) >= 0;
    va_end(args);
    sd_bus_message_unref(m);
    return sent;
}

static int snapshot(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct device_client *c = data;
    c->pending = sd_bus_slot_unref(c->pending);
    if (!c->owner[0]) return 0;
    struct device_state s = DEVICE_STATE_UNKNOWN;
    s.connected = true;
    if (!from_owner(c, m) || sd_bus_message_is_method_error(m, NULL) > 0 || apply(m, &s) < 0) {
        c->failed = true;
        return 0;
    }
    c->value = s;
    c->retry_s = 0;
    c->wifi.stale = c->bluetooth.stale = c->vpn.stale = c->place.stale = true;
    if (c->locating) request(c, "Location", "b", 1);
    if (c->wake_at) request(c, "WakeAt", "t", (uint64_t)c->wake_at);
    return 0;
}

static void forget(struct device_client *c)
{
    c->pending = sd_bus_slot_unref(c->pending);
    c->wifi.pending = sd_bus_slot_unref(c->wifi.pending);
    c->bluetooth.pending = sd_bus_slot_unref(c->bluetooth.pending);
    c->vpn.pending = sd_bus_slot_unref(c->vpn.pending);
    c->place.pending = sd_bus_slot_unref(c->place.pending);
    if (c->wifi.count || c->bluetooth.count || c->vpn.count || c->place.count) c->lists_changed = true;
    c->wifi = c->bluetooth = c->vpn = c->place = (struct list){0};
    c->owner[0] = 0;
    c->value = DEVICE_STATE_UNKNOWN;
}

static int owner(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct device_client *c = data;
    const char *sender = sd_bus_message_get_sender(m), *name = NULL;
    bool signal = sd_bus_message_is_signal(m, DBUS, "NameOwnerChanged") > 0;
    /* Ignore directed signals from unrelated peers before touching any state. */
    if (!sender || strcmp(sender, DBUS)) {
        if (!signal) c->failed = true;
        return 0;
    }
    forget(c);
    if (sd_bus_message_is_method_error(m, SD_BUS_ERROR_NAME_HAS_NO_OWNER) > 0) return 0;
    if ((signal && sd_bus_message_skip(m, "ss") < 0) ||
        (!signal && sd_bus_message_is_method_error(m, NULL) > 0) ||
        sd_bus_message_read(m, "s", &name) <= 0) {
        c->failed = true;
        return 0;
    }
    if (!*name) return 0;
    if (*name != ':' || strlen(name) >= sizeof c->owner) {
        c->failed = true;
        return 0;
    }
    strcpy(c->owner, name);
    if (call(c, &c->pending, "GetState", snapshot) < 0) c->failed = true;
    return 0;
}

static int installed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct device_client *c = data;
    if (sd_bus_message_is_method_error(m, NULL) > 0) c->failed = true;
    return 0;
}

static void disconnect(struct device_client *c)
{
    forget(c);
    c->bus = sd_bus_close_unref(c->bus);
    c->failed = c->more = false;
    /* A refused or absent service must not keep waking its clients. */
    c->retry_s = !c->retry_s ? 1 : c->retry_s < RETRY_MAX ? c->retry_s * 2 : RETRY_MAX;
    c->retry_at = now_us() + (uint64_t)c->retry_s * 1000000;
}

struct device_client *device_open(void)
{
    struct device_client *c = calloc(1, sizeof *c);
    if (c) c->value = DEVICE_STATE_UNKNOWN;
    return c;
}

void device_close(struct device_client *c)
{
    if (!c) return;
    disconnect(c);
    free(c);
}

static void dispatch(struct device_client *c)
{
    if (!c->bus) {
        if (now_us() < c->retry_at) return;
        /* Both matches come before the question who owns the name, so no
         * change is lost in between. Nothing here waits for an answer. */
        if (sd_bus_open_system(&c->bus) < 0 ||
            sd_bus_set_method_call_timeout(c->bus, 5000000) < 0 ||
            sd_bus_add_match_async(c->bus, NULL, DEVICE_MATCH, event, installed, c) < 0 ||
            sd_bus_add_match_async(c->bus, NULL, OWNER_MATCH, owner, installed, c) < 0 ||
            sd_bus_call_method_async(c->bus, &c->pending, DBUS, BUS_PATH, DBUS,
                                     "GetNameOwner", owner, c, "s", DEVICE) < 0) {
            disconnect(c);
            return;
        }
    }
    c->more = false;
    for (unsigned i = 0; i < 16; ++i) {
        int rc = sd_bus_process(c->bus, NULL);
        if (c->failed || (rc < 0 && rc != -EINTR)) {
            disconnect(c);
            return;
        }
        if (!rc) return;
    }
    c->more = true;
}

bool device_update(struct device_client *c, struct device_state *state)
{
    struct device_state next = DEVICE_STATE_UNKNOWN;
    bool changed = false;
    if (c) {
        dispatch(c);
        next = c->value;
        changed = c->lists_changed;
        c->lists_changed = false;
    }
    changed |= !same(state, &next);
    *state = next;
    return changed;
}

int device_poll(struct device_client *c, struct pollfd *peer, int timeout_ms)
{
    *peer = (struct pollfd){.fd = -1};
    if (!c) return timeout_ms;
    if (c->more) return 0;
    uint64_t until = c->retry_at;
    if (c->bus) {
        int fd = sd_bus_get_fd(c->bus), events = sd_bus_get_events(c->bus);
        if (fd < 0 || events < 0 || sd_bus_get_timeout(c->bus, &until) < 0) {
            disconnect(c);
            return 0;
        }
        *peer = (struct pollfd){.fd = fd, .events = (short)events};
    }
    if (until == UINT64_MAX) return timeout_ms;
    uint64_t now = now_us(), delay = until > now ? (until - now + 999) / 1000 : 0;
    if (delay > INT_MAX) delay = INT_MAX;
    return timeout_ms < 0 || delay < (unsigned)timeout_ms ? (int)delay : timeout_ms;
}

bool device_brightness(struct device_client *c, int level)
{
    return request(c, "SetBrightness", "u", (unsigned)(level < 1 ? 1 : level));
}

bool device_keypad_light(struct device_client *c, bool on) { return request(c, "SetKeypadLight", "b", (int)on); }
bool device_torch(struct device_client *c, bool on) { return request(c, "SetTorch", "b", (int)on); }

bool device_vibrate(struct device_client *c, unsigned on_ms, unsigned off_ms, unsigned repeats)
{
    return request(c, "Vibrate", "uuu", on_ms, off_ms, repeats);
}

bool device_volume(struct device_client *c, enum device_stream stream, int percent)
{
    static const char *const names[] = {"media", "ring", "call"};
    if ((unsigned)stream >= DEVICE_STREAMS) return false;
    return request(c, "SetVolume", "su", names[stream], (unsigned)(percent < 0 ? 0 : percent));
}

bool device_call_audio(struct device_client *c, int route)
{
    static const char *const names[] = {"speaker", "earpiece", "headset", "bluetooth"};
    if (route < DEVICE_UNKNOWN || route > DEVICE_BLUETOOTH) return false;
    return request(c, "CallAudio", "s", route == DEVICE_UNKNOWN ? "off" : names[route]);
}

bool device_mic_mute(struct device_client *c, bool mute) { return request(c, "MicMute", "b", (int)mute); }

bool device_radio(struct device_client *c, enum device_radio radio, bool on)
{
    static const char *const names[] = {"wifi", "bluetooth", "cellular", "flight", "hotspot"};
    if ((unsigned)radio >= DEVICE_RADIOS) return false;
    return request(c, "SetRadio", "sb", names[radio], (int)on);
}

bool device_time(struct device_client *c, int64_t by_hand)
{
    return by_hand >= 0 && request(c, "SetTime", "x", by_hand);
}

bool device_wake_at(struct device_client *c, int64_t unix_seconds)
{
    if (!c || unix_seconds < 0) return false;
    /* Kept here: a service that is not up yet, or restarts, hears it then. */
    c->wake_at = unix_seconds;
    return !c->value.connected || request(c, "WakeAt", "t", (uint64_t)unix_seconds);
}

bool device_power_off(struct device_client *c) { return request(c, "PowerOff", NULL); }
bool device_restart(struct device_client *c) { return request(c, "Restart", NULL); }
bool device_factory_reset(struct device_client *c) { return request(c, "FactoryReset", NULL); }

bool device_wifi_scan(struct device_client *c) { return request(c, "WifiScan", NULL); }

size_t device_wifi_list(struct device_client *c, struct device_wifi *out, size_t max)
{
    if (!c) return 0;
    c->wifi.wanted = true;
    if (c->wifi.stale) fetch(c, &c->wifi, "WifiNetworks", networks);
    size_t n = c->wifi.count < max ? c->wifi.count : max;
    if (n) memcpy(out, c->networks, n * sizeof *out);
    return n;
}

bool device_wifi_join(struct device_client *c, const char *name, const char *password)
{
    return name && request(c, "WifiJoin", "ss", name, password ? password : "");
}

bool device_wifi_forget(struct device_client *c, const char *name)
{
    return name && request(c, "WifiForget", "s", name);
}

bool device_hotspot(struct device_client *c, const char *name, const char *password)
{
    return name && request(c, "SetHotspot", "ss", name, password ? password : "");
}

bool device_bluetooth_scan(struct device_client *c, bool on) { return request(c, "BluetoothScan", "b", (int)on); }

size_t device_bluetooth_list(struct device_client *c, struct device_bluetooth *out, size_t max)
{
    if (!c) return 0;
    c->bluetooth.wanted = true;
    if (c->bluetooth.stale) fetch(c, &c->bluetooth, "BluetoothDevices", peers);
    size_t n = c->bluetooth.count < max ? c->bluetooth.count : max;
    if (n) memcpy(out, c->peers, n * sizeof *out);
    return n;
}

bool device_bluetooth_pair(struct device_client *c, const char *address)
{
    return address && request(c, "BluetoothPair", "s", address);
}

bool device_bluetooth_connect(struct device_client *c, const char *address, bool connect)
{
    return address && request(c, "BluetoothConnect", "sb", address, (int)connect);
}

bool device_bluetooth_forget(struct device_client *c, const char *address)
{
    return address && request(c, "BluetoothForget", "s", address);
}

size_t device_vpn_list(struct device_client *c, struct device_vpn *out, size_t max)
{
    if (!c) return 0;
    c->vpn.wanted = true;
    if (c->vpn.stale) fetch(c, &c->vpn, "VpnList", tunnels);
    size_t n = c->vpn.count < max ? c->vpn.count : max;
    if (n) memcpy(out, c->tunnels, n * sizeof *out);
    return n;
}

bool device_vpn_add(struct device_client *c, const char *name, const char *config)
{
    return name && config && request(c, "VpnAdd", "ss", name, config);
}

bool device_vpn_switch(struct device_client *c, const char *name, bool on)
{
    return name && request(c, "VpnSwitch", "sb", name, (int)on);
}

bool device_vpn_forget(struct device_client *c, const char *name)
{
    return name && request(c, "VpnForget", "s", name);
}

bool device_location(struct device_client *c, bool on)
{
    if (!c) return false;
    /* Kept here like the wake time. */
    c->locating = on;
    c->place.stale = true;
    if (!on) c->place.count = 0;
    return !c->value.connected || request(c, "Location", "b", (int)on);
}

bool device_position(struct device_client *c, struct device_position *out)
{
    if (!c || !c->locating) return false;
    c->place.wanted = true;
    if (c->place.stale) fetch(c, &c->place, "Position", place);
    if (c->place.count) *out = c->position;
    return c->place.count;
}

bool device_location_lookup(struct device_client *c, bool on) { return request(c, "LocationLookup", "b", (int)on); }

bool device_location_forget(struct device_client *c)
{
    if (c) c->place.count = 0;
    return request(c, "LocationForget", "");
}

/* Both calls that wait for their reply. */
static sd_bus_message *wait_reply(struct device_client *c, const char *member, const char *text)
{
    sd_bus_message *m = NULL, *reply = NULL;
    if (!c || !c->bus || !c->value.connected) return NULL;
    if (sd_bus_message_new_method_call(c->bus, &m, c->owner, PATH, DEVICE, member) >= 0 &&
        sd_bus_message_set_auto_start(m, false) >= 0 &&
        (!text || sd_bus_message_append(m, "s", text) >= 0)) sd_bus_call(c->bus, m, 200000, NULL, &reply);
    sd_bus_message_unref(m);
    return reply;
}

bool device_hotspot_read(struct device_client *c, char name[33], char password[64])
{
    const char *n, *p;
    name[0] = password[0] = 0;
    sd_bus_message *reply = wait_reply(c, "HotspotSettings", NULL);
    bool got = reply && sd_bus_message_sensitive(reply) >= 0 && sd_bus_message_read(reply, "ss", &n, &p) > 0;
    if (got) {
        copy_text(name, 33, n);
        copy_text(password, 64, p);
    }
    sd_bus_message_unref(reply);
    return got;
}

int device_inhibit(struct device_client *c, const char *why)
{
    sd_bus_message *reply = wait_reply(c, "Inhibit", why ? why : "");
    int fd = -1, held = -1;
    if (reply && sd_bus_message_read(reply, "h", &fd) > 0)
        held = fcntl(fd, F_DUPFD_CLOEXEC, 3);   /* the message closes its own copy */
    sd_bus_message_unref(reply);
    return held;
}
