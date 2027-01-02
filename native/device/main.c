/* openflip-device: the one process that owns the phone's small hardware.
 * `openflip-device daemon` is the service. Everything else is cli.c. */
#define _GNU_SOURCE
#include "internal.h"
#include "client.h"
#include "radio.h"
#include <errno.h>
#include <getopt.h>
#include <linux/netlink.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <systemd/sd-daemon.h>
#include <unistd.h>

int cli(int argc, char **argv);

enum { TICK_MS = 30000 };

static sd_event_source *tick_timer;

/* ---- bus ---- */

static int refused(sd_bus_error *error, const char *what)
{
    return sd_bus_error_setf(error, SD_BUS_ERROR_INVALID_ARGS, "%s", what);
}

static bool one_of(const char *word, const char *const *list)
{
    while (*list && strcmp(*list, word)) ++list;
    return *list;
}

static const char *const routes[] = {"speaker", "earpiece", "headset", "bluetooth", "off", NULL};
static const char *const streams[] = {"media", "ring", "call", NULL};
static const char *const radios[] = {"wifi", "bluetooth", "cellular", "flight", "hotspot", NULL};

static int done(sd_bus_message *m, int rc)
{
    return rc < 0 ? rc : sd_bus_reply_method_return(m, NULL);
}

static int get_state(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    sd_bus_message *reply = NULL;
    int rc = sd_bus_message_new_method_return(m, &reply);
    if (rc >= 0) rc = state_append(data, reply);
    if (rc >= 0) rc = sd_bus_send(NULL, reply, NULL);
    sd_bus_message_unref(reply);
    return rc < 0 ? rc : 1;
}

static int set_brightness(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    uint32_t level;
    int rc = sd_bus_message_read(m, "u", &level);
    return done(m, rc < 0 ? rc : lights_set(data, "brightness", level > 14 ? 14 : (int)level));
}

static int set_light(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    int on, rc = sd_bus_message_read(m, "b", &on);
    bool torch = !strcmp(sd_bus_message_get_member(m), "SetTorch");
    if (rc >= 0) rc = lights_set(data, torch ? "torch" : "keypad_light", on);
    if (rc >= 0) power_check(data);
    return done(m, rc);
}

static int vibrate(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    uint32_t on, off, repeats;
    int rc = sd_bus_message_read(m, "uuu", &on, &off, &repeats);
    if (rc < 0) return rc;
    lights_vibrate(data, on, off, repeats);
    power_check(data);
    return done(m, 0);
}

static int set_volume(sd_bus_message *m, void *data, sd_bus_error *error)
{
    const char *stream;
    uint32_t percent;
    int rc = sd_bus_message_read(m, "su", &stream, &percent);
    if (rc < 0) return rc;
    if (!one_of(stream, streams)) return refused(error, "stream: media, ring or call");
    return done(m, audio_volume(data, stream, percent > 100 ? 100 : (int)percent));
}

static int set_route(sd_bus_message *m, void *data, sd_bus_error *error)
{
    const char *route;
    int rc = sd_bus_message_read(m, "s", &route);
    if (rc < 0) return rc;
    if (!one_of(route, routes)) return refused(error, "route: speaker, earpiece, headset, bluetooth or off");
    bool call = !strcmp(sd_bus_message_get_member(m), "CallAudio");
    return done(m, call ? audio_call(data, route) : audio_route(data, route));
}

static int mic_mute(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    int on, rc = sd_bus_message_read(m, "b", &on);
    return done(m, rc < 0 ? rc : audio_mic_mute(data, on));
}

static int set_radio(sd_bus_message *m, void *data, sd_bus_error *error)
{
    const char *radio;
    int on, rc = sd_bus_message_read(m, "sb", &radio, &on);
    if (rc < 0) return rc;
    if (!one_of(radio, radios)) return refused(error, "radio: wifi, bluetooth, cellular, flight or hotspot");
    return done(m, radio_set(data, radio, on));
}

static int set_time(sd_bus_message *m, void *data, sd_bus_error *error)
{
    int64_t now;
    int rc = sd_bus_message_read(m, "x", &now);
    if (rc < 0) return rc;
    if (now < 0) return refused(error, "time in seconds since 1970, or 0 to follow the networks");
    return done(m, time_by_hand(data, now));
}

static int wake_at(sd_bus_message *m, void *data, sd_bus_error *error)
{
    uint64_t when;
    int rc = sd_bus_message_read(m, "t", &when);
    if (rc < 0) return rc;
    if (when > INT64_MAX / 1000000) return refused(error, "time in seconds since 1970");
    return done(m, power_wake_at(data, (int64_t)when));
}

static int inhibit(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    const char *why;
    int rc = sd_bus_message_read(m, "s", &why);
    if (rc < 0) return rc;
    int fd = power_inhibit(data, why);
    if (fd < 0) return fd;
    rc = sd_bus_reply_method_return(m, "h", fd);
    close(fd);      /* the reply has its own copy, the caller gets the only one left */
    return rc;
}

static int turn_off(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    const char *member = sd_bus_message_get_member(m);
    return done(m, power_down(data, !strcmp(member, "PowerOff") ? "poweroff" :
                                    !strcmp(member, "Restart") ? "reboot" : "factory-reset"));
}

static int wifi_scan(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    return done(m, wifi_scan_start(data));
}

static int list(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    const char *member = sd_bus_message_get_member(m);
    sd_bus_message *reply = NULL;
    int rc = sd_bus_message_new_method_return(m, &reply);
    if (rc >= 0) rc = !strcmp(member, "WifiNetworks") ? wifi_networks(data, reply) :
                      !strcmp(member, "VpnList") ? vpn_list(data, reply) :
                      !strcmp(member, "Position") ? location_position(data, m, reply) :
                      bluetooth_devices(data, reply);
    if (rc >= 0) rc = sd_bus_send(NULL, reply, NULL);
    sd_bus_message_unref(reply);
    return rc < 0 ? rc : 1;
}

static int wifi_join(sd_bus_message *m, void *data, sd_bus_error *error)
{
    const char *name, *password;
    int rc = sd_bus_message_read(m, "ss", &name, &password);
    if (rc < 0) return rc;
    if (!*name || strlen(name) > 32) return refused(error, "network name: 1 to 32 bytes");
    return done(m, wifi_join_network(data, name, *password ? password : NULL));
}

static int set_hotspot(sd_bus_message *m, void *data, sd_bus_error *error)
{
    const char *name, *password;
    int rc = sd_bus_message_read(m, "ss", &name, &password);
    if (rc < 0) return rc;
    if (!*name || strlen(name) > 32) return refused(error, "network name: 1 to 32 bytes");
    return done(m, hotspot_settings(data, name, *password ? password : NULL));
}

static int hotspot_show(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    char name[33], password[64];
    sd_bus_message *reply = NULL;
    int rc = hotspot_read(data, name, password);
    if (rc >= 0) rc = sd_bus_message_new_method_return(m, &reply);
    if (rc >= 0) rc = sd_bus_message_sensitive(reply);
    if (rc >= 0) rc = sd_bus_message_append(reply, "ss", name, password);
    if (rc >= 0) rc = sd_bus_send(NULL, reply, NULL);
    sd_bus_message_unref(reply);
    explicit_bzero(password, sizeof password);
    return rc < 0 ? rc : 1;
}

static int add_vpn(sd_bus_message *m, void *data, sd_bus_error *error)
{
    const char *name, *config;
    char why[96];
    int rc = sd_bus_message_read(m, "ss", &name, &config);
    if (rc < 0) return rc;
    rc = vpn_add(data, name, config, why);
    return rc == -EINVAL ? refused(error, why) : done(m, rc);
}

static int switch_vpn(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    const char *name;
    int on, rc = sd_bus_message_read(m, "sb", &name, &on);
    return done(m, rc < 0 ? rc : vpn_switch(data, name, on));
}

static int set_location(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    int on, rc = sd_bus_message_read(m, "b", &on);
    return done(m, rc < 0 ? rc : location_want(data, m, on));
}

static int location_keep(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    if (!strcmp(sd_bus_message_get_member(m), "LocationForget")) return done(m, location_forget(data));
    int on, rc = sd_bus_message_read(m, "b", &on);
    return done(m, rc < 0 ? rc : location_lookup(data, on));
}

static int bt_scan(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    int on, rc = sd_bus_message_read(m, "b", &on);
    return done(m, rc < 0 ? rc : bluetooth_scan(data, on));
}

/* WifiForget, VpnForget, BluetoothPair, BluetoothForget and BluetoothConnect. */
static int by_name(sd_bus_message *m, void *data, sd_bus_error *error)
{
    const char *member = sd_bus_message_get_member(m), *name;
    int on, rc = sd_bus_message_read(m, "s", &name);
    if (rc < 0) return rc;
    if (!strcmp(member, "WifiForget")) return done(m, wifi_forget_network(data, name));
    if (!strcmp(member, "VpnForget")) return done(m, vpn_forget(data, name));
    if (strlen(name) != 17) return refused(error, "address: 00:11:22:33:44:55");
    if (!strcmp(member, "BluetoothPair")) return done(m, bluetooth_pair(data, name));
    if (!strcmp(member, "BluetoothForget")) return done(m, bluetooth_forget(data, name));
    rc = sd_bus_message_read(m, "b", &on);
    return done(m, rc < 0 ? rc : bluetooth_connect(data, name, on));
}

/* Who may call what is decided in org.openflip.Device1.conf alone. */
#define METHOD(name, in, out, call) SD_BUS_METHOD(name, in, out, call, SD_BUS_VTABLE_UNPRIVILEGED)
#define SECRET(name, in, out, call) \
    SD_BUS_METHOD(name, in, out, call, SD_BUS_VTABLE_UNPRIVILEGED | SD_BUS_VTABLE_SENSITIVE)
static const sd_bus_vtable table[] = {
    SD_BUS_VTABLE_START(0),
    METHOD("GetState", "", "a{sv}", get_state),
    METHOD("SetBrightness", "u", "", set_brightness),
    METHOD("SetKeypadLight", "b", "", set_light),
    METHOD("SetTorch", "b", "", set_light),
    METHOD("Vibrate", "uuu", "", vibrate),
    METHOD("SetVolume", "su", "", set_volume),
    METHOD("AudioRoute", "s", "", set_route),
    METHOD("CallAudio", "s", "", set_route),
    METHOD("MicMute", "b", "", mic_mute),
    METHOD("SetRadio", "sb", "", set_radio),
    METHOD("Radio", "sb", "", set_radio),     /* what openflip-phone calls it */
    METHOD("SetTime", "x", "", set_time),
    METHOD("WakeAt", "t", "", wake_at),
    METHOD("Inhibit", "s", "h", inhibit),
    METHOD("PowerOff", "", "", turn_off),
    METHOD("Restart", "", "", turn_off),
    METHOD("FactoryReset", "", "", turn_off),
    METHOD("WifiScan", "", "", wifi_scan),
    METHOD("WifiNetworks", "", "a(subbb)", list),
    SECRET("WifiJoin", "ss", "", wifi_join),
    METHOD("WifiForget", "s", "", by_name),
    SECRET("SetHotspot", "ss", "", set_hotspot),
    SECRET("HotspotSettings", "", "ss", hotspot_show),
    METHOD("VpnList", "", "a(sb)", list),
    SECRET("VpnAdd", "ss", "", add_vpn),
    METHOD("VpnSwitch", "sb", "", switch_vpn),
    METHOD("VpnForget", "s", "", by_name),
    METHOD("Location", "b", "", set_location),
    METHOD("Position", "", "bdddx", list),
    METHOD("LocationLookup", "b", "", location_keep),
    METHOD("LocationForget", "", "", location_keep),
    METHOD("BluetoothScan", "b", "", bt_scan),
    METHOD("BluetoothDevices", "", "a(ssbbb)", list),
    METHOD("BluetoothPair", "s", "", by_name),
    METHOD("BluetoothConnect", "sb", "", by_name),
    METHOD("BluetoothForget", "s", "", by_name),
    SD_BUS_SIGNAL("Changed", "a{sv}", 0),
    SD_BUS_SIGNAL("WifiNetworksChanged", "", 0),
    SD_BUS_SIGNAL("BluetoothDevicesChanged", "", 0),
    SD_BUS_SIGNAL("VpnChanged", "", 0),
    SD_BUS_SIGNAL("PositionChanged", "", 0),
    SD_BUS_VTABLE_END
};

/* ---- kernel events ---- */

static int uevents(sd_event_source *source, int fd, uint32_t events, void *data)
{
    (void)source; (void)events;
    struct device *d = data;
    bool battery = false, lights = false, storage = false, usb = false;
    char text[8192];
    for (;;) {
        struct sockaddr_nl from = {0};
        socklen_t size = sizeof from;
        ssize_t n = recvfrom(fd, text, sizeof text - 1, MSG_DONTWAIT, (struct sockaddr *)&from, &size);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && errno == ENOBUFS) {    /* some were lost: look at everything */
            battery = lights = storage = true;
            continue;
        }
        if (n < 0) break;
        /* Only the kernel has port 0. */
        if (from.nl_family == AF_NETLINK && from.nl_pid) continue;
        text[n] = 0;
        bool change = false;
        const char *subsystem = "";
        for (char *line = text; line < text + n; line += strlen(line) + 1) {
            if (!strncmp(line, "SUBSYSTEM=", 10)) subsystem = line + 10;
            if (!strcmp(line, "ACTION=change")) change = true;
        }
        if (!strcmp(subsystem, "power_supply")) battery = true;
        /* A change of these is our own writing. */
        else if (!strcmp(subsystem, "leds") || !strcmp(subsystem, "backlight")) lights |= !change;
        else if (!strcmp(subsystem, "udc")) usb = true;     /* somebody took the phone off the cable */
        else if (!strcmp(subsystem, "mmc") || !strcmp(subsystem, "block")) storage = true;
    }
    if (battery) battery_refresh(d);
    if (lights) lights_refresh(d);
    if (storage) storage_refresh(d);
    if (battery || lights || usb) power_check(d);
    return 0;
}

static int uevents_start(struct device *d, const char *test_socket)
{
    int fd, rc;
    if (test_socket) {
        struct sockaddr_un local = {.sun_family = AF_UNIX};
        snprintf(local.sun_path, sizeof local.sun_path, "%s", test_socket);
        unlink(test_socket);
        fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        rc = bind(fd, (struct sockaddr *)&local, sizeof local);
    } else {
        struct sockaddr_nl kernel = {.nl_family = AF_NETLINK, .nl_groups = 1};
        fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);
        rc = bind(fd, (struct sockaddr *)&kernel, sizeof kernel);
    }
    return rc ? -errno : sd_event_add_io(d->event, NULL, fd, EPOLLIN, uevents, d);
}

/* The only regular wakeup, and only while the phone is awake. */
static int tick(sd_event_source *source, uint64_t now, void *data)
{
    (void)source; (void)now;
    struct device *d = data;
    battery_refresh(d);
    storage_refresh(d);
    power_check(d);
    timer_arm(d, &tick_timer, TICK_MS, tick);
    return 0;
}

static int serve(int argc, char **argv)
{
    struct device d = {.sysfs = "/sys", .dev = "/dev", .state_dir = "/var/lib/openflip/device"};
    const char *test_socket = NULL;
    static const struct option options[] = {
        {"sysfs", required_argument, NULL, 's'}, {"dev", required_argument, NULL, 'd'},
        {"state", required_argument, NULL, 'k'}, {"uevents", required_argument, NULL, 'u'},
        {"hurry", required_argument, NULL, 'h'}, {0}
    };
    for (int o; (o = getopt_long(argc, argv, "", options, NULL)) != -1;) switch (o) {
        case 's': d.sysfs = optarg; break;
        case 'd': d.dev = optarg; break;
        case 'k': d.state_dir = optarg; break;
        case 'u': test_socket = optarg; break;
        case 'h': hurry = (unsigned)atoi(optarg) ? (unsigned)atoi(optarg) : 1; break;
        default: return 2;
    }

    static const struct { const char *name; int (*start)(struct device *); } modules[] = {
        {"settings", state_start}, {"battery", battery_start}, {"lights", lights_start},
        {"storage", storage_start}, {"audio", audio_start}, {"radio", radio_start},
        {"wifi", wifi_start}, {"bluetooth", bluetooth_start}, {"vpn", vpn_start},
        {"location", location_start}, {"power", power_start},
    };
    int rc = sd_event_default(&d.event);
    if (rc >= 0) rc = sd_event_set_signal_exit(d.event, true);
    if (rc >= 0) rc = sd_bus_open_system(&d.bus);
    if (rc >= 0) rc = sd_bus_set_exit_on_disconnect(d.bus, true);
    /* The last request, which turns the satellite receiver off, still has to go out. */
    if (rc >= 0) rc = sd_bus_set_close_on_exit(d.bus, false);
    if (rc >= 0) rc = sd_bus_attach_event(d.bus, d.event, SD_EVENT_PRIORITY_NORMAL);
    if (rc >= 0) rc = sd_bus_add_object_vtable(d.bus, NULL, DEVICE_PATH, DEVICE, table, &d);
    if (rc < 0) {
        note("bus: %s", strerror(-rc));
        return 1;
    }
    /* Listen first, then look, so nothing can change unseen in between. */
    if ((rc = uevents_start(&d, test_socket)) < 0) note("kernel events: %s", strerror(-rc));
    for (unsigned i = 0; i < sizeof modules / sizeof *modules; ++i)
        if ((rc = modules[i].start(&d)) < 0) {
            note("%s: %s", modules[i].name, strerror(-rc));
            return 1;
        }
    timer_arm(&d, &tick_timer, TICK_MS, tick);
    /* The name comes last: whoever sees it gets a full answer. */
    rc = sd_bus_request_name(d.bus, DEVICE, 0);
    if (rc >= 0) rc = sd_event_loop(d.event);
    if (rc < 0) note("stopped: %s", strerror(-rc));
    lights_stop(&d);
    location_stop(&d);
    settings_flush(&d);
    sd_bus_flush_close_unref(d.bus);
    sd_event_unref(d.event);
    return rc != 0;     /* also when the bus went away */
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "daemon")) return serve(argc - 1, argv + 1);
    return cli(argc, argv);
}
