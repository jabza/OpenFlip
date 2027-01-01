/* Bluetooth devices, through BlueZ on the system bus.
 *
 * bluetoothd keeps the keys. This file switches the adapter on, gives it
 * an address when the loader did not, and answers the pairing questions.
 * It accepts only the device the owner picked, and one that is paired. */
#define _GNU_SOURCE
#include "internal.h"
#include "radio.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <unistd.h>

#define BLUEZ "org.bluez"
#define ADAPTER BLUEZ ".Adapter1"
#define DEVICE1 BLUEZ ".Device1"
#define OBJECTS "org.freedesktop.DBus.ObjectManager"
#define PROPERTIES "org.freedesktop.DBus.Properties"
#define AGENT "/org/openflip/Device1/agent"
#ifndef PERSIST_DIR
#define PERSIST_DIR "/run/factory/persist"
#endif
enum { MAX_DEVICES = 48, SCAN_MS = 60000, ADAPTER_MS = 4000 };

static struct device *self;
static struct peer {
    char path[64], address[18], name[33];
    bool named, paired, connected, audio;
} peers[MAX_DEVICES];
static size_t count;
static struct {
    bool running, powered;
    unsigned waits;
    char adapter[32], picked[64];
    sd_event_source *wait, *scan;
} bt;

static void publish(void)
{
    bool connected = false, audio = false;
    for (size_t i = 0; i < count; i++) {
        connected |= peers[i].connected;
        audio |= peers[i].connected && peers[i].audio;
    }
    state_int(self, "bluetooth", connected ? DEVICE_ONLINE : DEVICE_ON);
    state_int(self, "bluetooth_audio", audio);
}

static struct peer *by_path(const char *path)
{
    for (size_t i = 0; i < count; i++)
        if (!strcmp(peers[i].path, path)) return &peers[i];
    return NULL;
}

static struct peer *by_address(const char *address)
{
    for (size_t i = 0; i < count; i++)
        if (!strcasecmp(peers[i].address, address)) return &peers[i];
    return NULL;
}

/* ---- address ---- */

static bool usable(const unsigned char a[6])
{
    static const unsigned char none[6] = {0};
    /* Lowest byte first. The last one holds the group bit. */
    return memcmp(a, none, 6) && !(a[5] & 1);
}

static bool factory_address(unsigned char a[6])
{
    static const char *const files[] = {PERSIST_DIR "/bluetooth/.bt_nv.bin", PERSIST_DIR "/.bt_nv.bin"};
    for (unsigned i = 0; i < 2; i++) {
        unsigned char item[9];
        int fd = open(files[i], O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) continue;
        ssize_t n = read(fd, item, sizeof item);
        close(fd);
        /* One item, number 1, six bytes long. */
        if (n != sizeof item || item[0] != 1 || item[1] != 1 || item[2] != 6) continue;
        memcpy(a, item + 3, 6);
        if (usable(a)) return true;
    }
    return false;
}

static bool kept_address(unsigned char a[6])
{
    char text[13];
    if (setting_string(self, "bluetooth_address", text, sizeof text) &&
        sscanf(text, "%2hhx%2hhx%2hhx%2hhx%2hhx%2hhx", a, a + 1, a + 2, a + 3, a + 4, a + 5) == 6 && usable(a))
        return true;
    if (getrandom(a, 6, 0) != 6) return false;
    a[5] = (a[5] & 0xfc) | 2; /* ours, and nobody else's by mistake */
    snprintf(text, sizeof text, "%02x%02x%02x%02x%02x%02x", a[0], a[1], a[2], a[3], a[4], a[5]);
    setting_set_string(self, "bluetooth_address", text);
    return true;
}

/* The chip has no address of its own. lk2nd normally writes one into the
 * device tree. Without it the kernel keeps hci0 back as unconfigured, and
 * BlueZ shows no adapter, until the management channel names one. */
static void give_address(void)
{
    struct { unsigned short family, device, channel; } control = {31 /* AF_BLUETOOTH */, 0xffff, 3};
    struct { unsigned char header[6], address[6]; } set = {{0x39, 0, 0, 0, 6, 0}, {0}}; /* hci0 */
    if (!factory_address(set.address) && !kept_address(set.address)) return;
    int fd = socket(control.family, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, 1 /* BTPROTO_HCI */);
    if (fd < 0) return;
    if (bind(fd, (struct sockaddr *)&control, sizeof control) || write(fd, &set, sizeof set) < 0)
        note("bluetooth: address: %s", strerror(errno));
    close(fd);
}

/* ---- adapter ---- */

static int set_property(const char *path, const char *interface, const char *key, sd_bus_message_handler_t done)
{
    return sd_bus_call_method_async(self->bus, NULL, BLUEZ, path, PROPERTIES, "Set", done, NULL,
                                    "ssv", interface, key, "b", 1);
}

static int powered(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    if (!bt.running) return 0;
    bt.powered = !sd_bus_message_is_method_error(m, NULL);
    if (bt.powered) publish();
    else state_int(self, "bluetooth", DEVICE_FAILED);
    return 0;
}

static int agent_ready(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)m; (void)data; (void)error;
    if (bt.running)
        sd_bus_call_method_async(self->bus, NULL, BLUEZ, "/org/bluez", BLUEZ ".AgentManager1",
                                 "RequestDefaultAgent", NULL, NULL, "o", AGENT);
    return 0;
}

static void adapter_found(const char *path)
{
    if (bt.adapter[0] || strlen(path) >= sizeof bt.adapter) return;
    strcpy(bt.adapter, path);
    timer_stop(bt.wait);
    /* Nothing on the phone can show a code yet, see docs/connectivity.md. */
    sd_bus_call_method_async(self->bus, NULL, BLUEZ, "/org/bluez", BLUEZ ".AgentManager1", "RegisterAgent",
                             agent_ready, NULL, "os", AGENT, "NoInputNoOutput");
    set_property(path, ADAPTER, "Powered", powered);
}

static int adapter_missing(sd_event_source *s, uint64_t now, void *data)
{
    (void)s; (void)now; (void)data;
    if (!bt.running || bt.adapter[0]) return 0;
    if (bt.waits++) state_int(self, "bluetooth", DEVICE_FAILED);
    else {
        give_address();
        timer_arm(self, &bt.wait, 2 * ADAPTER_MS, adapter_missing);
    }
    return 0;
}

/* ---- objects ---- */

static void copy_name(char out[33], const char *name)
{
    size_t n = strlen(name);
    if (n > 32) for (n = 32; n && (name[n] & 0xc0) == 0x80;) n--; /* not within a letter */
    memcpy(out, name, n);
    out[n] = 0;
}

static int read_peer(sd_bus_message *m, struct peer *p)
{
    const char *key, *text;
    int r = sd_bus_message_enter_container(m, 'a', "{sv}");
    while (r >= 0 && (r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        int flag;
        if ((r = sd_bus_message_read(m, "s", &key)) < 0) return r;
        if (!strcmp(key, "Address")) {
            if ((r = sd_bus_message_read(m, "v", "s", &text)) >= 0) snprintf(p->address, sizeof p->address, "%s", text);
        } else if (!strcmp(key, "Alias")) {
            if ((r = sd_bus_message_read(m, "v", "s", &text)) >= 0) copy_name(p->name, text);
        } else if (!strcmp(key, "Name")) {
            p->named = true; /* without one the alias is only the address */
            r = sd_bus_message_skip(m, "v");
        } else if (!strcmp(key, "Icon")) {
            if ((r = sd_bus_message_read(m, "v", "s", &text)) >= 0) p->audio |= !strncmp(text, "audio-", 6);
        } else if (!strcmp(key, "Paired") || !strcmp(key, "Connected")) {
            if ((r = sd_bus_message_read(m, "v", "b", &flag)) >= 0) *(key[0] == 'P' ? &p->paired : &p->connected) = flag;
        } else if (!strcmp(key, "UUIDs")) {
            r = sd_bus_message_enter_container(m, 'v', "as");
            if (r >= 0) r = sd_bus_message_enter_container(m, 'a', "s");
            /* Headphones, a headset, a hands-free kit. */
            while (r >= 0 && (r = sd_bus_message_read(m, "s", &text)) > 0)
                p->audio |= !strncasecmp(text, "0000110b-", 9) || !strncasecmp(text, "00001108-", 9) ||
                            !strncasecmp(text, "0000111e-", 9);
            if (r >= 0) r = sd_bus_message_exit_container(m);
            if (r >= 0) r = sd_bus_message_exit_container(m);
        } else r = sd_bus_message_skip(m, "v");
        if (r >= 0) r = sd_bus_message_exit_container(m);
    }
    return r < 0 ? r : sd_bus_message_exit_container(m);
}

static void peers_changed(void)
{
    if (bt.powered) publish();
    emit_changed(self, "BluetoothDevicesChanged");
}

static int read_object(sd_bus_message *m)
{
    const char *path, *interface;
    bool changed = false;
    int r = sd_bus_message_read(m, "o", &path);
    if (r >= 0) r = sd_bus_message_enter_container(m, 'a', "{sa{sv}}");
    while (r >= 0 && (r = sd_bus_message_enter_container(m, 'e', "sa{sv}")) > 0) {
        r = sd_bus_message_read(m, "s", &interface);
        struct peer *p = NULL;
        if (r >= 0 && !strcmp(interface, ADAPTER)) adapter_found(path);
        if (r >= 0 && !strcmp(interface, DEVICE1) && strlen(path) < sizeof p->path && !(p = by_path(path)) &&
            count < MAX_DEVICES) {
            p = &peers[count++];
            *p = (struct peer){0};
            strcpy(p->path, path);
        }
        if (r >= 0) r = p ? read_peer(m, p) : sd_bus_message_skip(m, "a{sv}");
        changed |= p != NULL;
        if (r >= 0) r = sd_bus_message_exit_container(m);
    }
    if (changed) peers_changed();
    return r < 0 ? r : sd_bus_message_exit_container(m);
}

static int object_list(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    if (!bt.running || sd_bus_message_is_method_error(m, NULL) ||
        sd_bus_message_enter_container(m, 'a', "{oa{sa{sv}}}") < 0) return 0;
    while (sd_bus_message_enter_container(m, 'e', "oa{sa{sv}}") > 0)
        if (read_object(m) < 0 || sd_bus_message_exit_container(m) < 0) break;
    return 0;
}

static int object_added(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    if (bt.running) read_object(m);
    return 0;
}

static int object_removed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *path;
    if (!bt.running || sd_bus_message_read(m, "o", &path) < 0) return 0;
    struct peer *p = by_path(path);
    if (p) {
        *p = peers[--count];
        peers_changed();
    } else if (!strcmp(path, bt.adapter)) {
        /* A new address makes it leave and return. So does a crash. */
        bt.adapter[0] = 0;
        bt.powered = false;
        state_int(self, "bluetooth", DEVICE_STARTING);
        timer_arm(self, &bt.wait, 2 * ADAPTER_MS, adapter_missing);
    }
    return 0;
}

static int peer_changed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *interface;
    struct peer *p = by_path(sd_bus_message_get_path(m));
    if (!p || sd_bus_message_read(m, "s", &interface) < 0 || strcmp(interface, DEVICE1)) return 0;
    struct peer old = *p;
    read_peer(m, p);
    /* While scanning, the signal strength alone changes many times. */
    if (memcmp(&old, p, sizeof old)) peers_changed();
    return 0;
}

/* ---- pairing ---- */

static int refuse(sd_bus_message *m)
{
    return sd_bus_reply_method_errorf(m, BLUEZ ".Error.Rejected", "Not picked by the owner");
}

/* RequestConfirmation(ou), RequestAuthorization(o), AuthorizeService(os) */
static int confirm(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *path;
    int r = sd_bus_message_read(m, "o", &path);
    if (r < 0) return r;
    const struct peer *p = by_path(path);
    bool known = p && p->paired && !strcmp(sd_bus_message_get_member(m), "AuthorizeService");
    return known || (bt.picked[0] && !strcmp(path, bt.picked)) ? sd_bus_reply_method_return(m, NULL) : refuse(m);
}

/* Old headsets have a fixed code instead of a question. */
static int pin_code(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *path;
    int r = sd_bus_message_read(m, "o", &path);
    if (r < 0) return r;
    return bt.picked[0] && !strcmp(path, bt.picked) ? sd_bus_reply_method_return(m, "s", "0000") : refuse(m);
}

static int cannot_show(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    return refuse(m);
}

static int nothing(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    return sd_bus_reply_method_return(m, NULL);
}

static const sd_bus_vtable agent[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Release", "", "", nothing, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Cancel", "", "", nothing, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestPinCode", "o", "s", pin_code, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("DisplayPinCode", "os", "", cannot_show, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestPasskey", "o", "u", cannot_show, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("DisplayPasskey", "ouq", "", cannot_show, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestConfirmation", "ou", "", confirm, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestAuthorization", "o", "", confirm, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("AuthorizeService", "os", "", confirm, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END
};

static int paired(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    char path[sizeof bt.picked];
    strcpy(path, bt.picked);
    bt.picked[0] = 0;
    if (!path[0] || !bt.running) return 0;
    if (sd_bus_message_is_method_error(m, NULL) && !sd_bus_message_is_method_error(m, BLUEZ ".Error.AlreadyExists"))
        return 0; /* the list still says it is not paired */
    /* Trusted lets a headset connect again by itself. */
    set_property(path, DEVICE1, "Trusted", NULL);
    sd_bus_call_method_async(self->bus, NULL, BLUEZ, path, DEVICE1, "Connect", NULL, NULL, NULL);
    return 0;
}

static int scan_over(sd_event_source *s, uint64_t now, void *data)
{
    (void)s; (void)now; (void)data;
    bluetooth_scan(self, false);
    return 0;
}

int bluetooth_scan(struct device *d, bool on)
{
    if (!bt.running || !bt.adapter[0]) return -ENETDOWN;
    /* Looking for devices costs more than anything else here. */
    if (on) timer_arm(d, &bt.scan, SCAN_MS, scan_over);
    else timer_stop(bt.scan);
    return sd_bus_call_method_async(d->bus, NULL, BLUEZ, bt.adapter, ADAPTER,
                                    on ? "StartDiscovery" : "StopDiscovery", NULL, NULL, NULL);
}

int bluetooth_devices(struct device *d, sd_bus_message *reply)
{
    (void)d;
    int r = sd_bus_message_open_container(reply, 'a', "(ssbbb)");
    for (int pass = 1; pass >= 0; pass--) /* paired ones first */
        for (size_t i = 0; r >= 0 && i < count; i++) {
            const struct peer *p = &peers[i];
            if (p->paired == pass && (p->paired || p->named))
                r = sd_bus_message_append(reply, "(ssbbb)", p->address, p->name, p->paired, p->connected, p->audio);
        }
    return r < 0 ? r : sd_bus_message_close_container(reply);
}

int bluetooth_pair(struct device *d, const char *address)
{
    const struct peer *p = by_address(address);
    if (!bt.running || !p) return -ENOENT;
    if (bt.picked[0]) return -EBUSY;
    bluetooth_scan(d, false);
    sd_bus_message *m = NULL;
    int r = sd_bus_message_new_method_call(d->bus, &m, BLUEZ, p->path, DEVICE1, "Pair");
    if (r >= 0) r = sd_bus_call_async(d->bus, NULL, m, paired, NULL, 60 * UINT64_C(1000000));
    if (r >= 0) strcpy(bt.picked, p->path);
    sd_bus_message_unref(m);
    return r;
}

int bluetooth_connect(struct device *d, const char *address, bool connect)
{
    const struct peer *p = by_address(address);
    if (!bt.running || !p) return -ENOENT;
    return sd_bus_call_method_async(d->bus, NULL, BLUEZ, p->path, DEVICE1, connect ? "Connect" : "Disconnect",
                                    NULL, NULL, NULL);
}

int bluetooth_forget(struct device *d, const char *address)
{
    const struct peer *p = by_address(address);
    if (!bt.running || !p || !bt.adapter[0]) return -ENOENT;
    return sd_bus_call_method_async(d->bus, NULL, BLUEZ, bt.adapter, ADAPTER, "RemoveDevice", NULL, NULL, "o", p->path);
}

/* ---- unit ---- */

void bluetooth_unit(struct device *d, int link)
{
    self = d;
    timer_stop(bt.wait);
    timer_stop(bt.scan);
    bool had = count;
    count = 0;
    bt.running = link == DEVICE_ON;
    bt.powered = false;
    bt.waits = 0;
    bt.adapter[0] = bt.picked[0] = 0;
    state_int(d, "bluetooth", bt.running ? DEVICE_STARTING : link);
    state_int(d, "bluetooth_audio", link == DEVICE_OFF ? 0 : DEVICE_UNKNOWN);
    if (had) emit_changed(d, "BluetoothDevicesChanged");
    if (!bt.running) return;
    timer_arm(d, &bt.wait, ADAPTER_MS, adapter_missing);
    sd_bus_call_method_async(d->bus, NULL, BLUEZ, "/", OBJECTS, "GetManagedObjects", object_list, NULL, NULL);
}

int bluetooth_start(struct device *d)
{
    self = d;
    int r = sd_bus_add_object_vtable(d->bus, NULL, AGENT, BLUEZ ".Agent1", agent, NULL);
    if (r < 0) return r;
    sd_bus_match_signal_async(d->bus, NULL, BLUEZ, "/", OBJECTS, "InterfacesAdded", object_added, NULL, NULL);
    sd_bus_match_signal_async(d->bus, NULL, BLUEZ, "/", OBJECTS, "InterfacesRemoved", object_removed, NULL, NULL);
    sd_bus_match_signal_async(d->bus, NULL, BLUEZ, NULL, PROPERTIES, "PropertiesChanged", peer_changed, NULL, NULL);
    return 0;
}
