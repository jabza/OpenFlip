/* The rest of the phone for tests/device-service.py: the audio, radio,
 * Wi-Fi and Bluetooth modules, a systemd that only writes down what it was
 * asked, and the kernel answers a plain file cannot give. Link with
 * -Wl,--wrap=attr_write,--wrap=ioctl. */
#define _GNU_SOURCE
#include "internal.h"
#include "client.h"
#include "radio.h"
#include <errno.h>
#include <linux/input.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

int __real_attr_write(struct device *, const char *path, const char *value);
int __wrap_attr_write(struct device *d, const char *path, const char *value)
{
    char text[64], lines[16] = "";
    if (!strcmp(path, "power/wakeup_count")) {
        /* The kernel refuses a number that is no longer the current one. */
        attr_read(d, path, text, sizeof text);
        note("kernel: wakeup_count %s, now %s", value, text);
        return strcmp(text, value) ? -EINVAL : 0;
    }
    if (!strcmp(path, "power/state")) {
        if (!attr_read(d, "power/refuse", text, sizeof text)) return -EBUSY;
        /* A wake event counts, and the alarm timer is what would be in the RTC. */
        attr_read(d, "power/wakeup_count", text, sizeof text);
        snprintf(lines, sizeof lines, "%d\n", atoi(text) + 1);
        __real_attr_write(d, "power/wakeup_count", lines);
        note("kernel: sleep");
        return 0;
    }
    return __real_attr_write(d, path, value);
}

int __real_ioctl(int fd, unsigned long request, ...);
int __wrap_ioctl(int fd, unsigned long request, ...)
{
    va_list args;
    va_start(args, request);
    void *argument = va_arg(args, void *);
    va_end(args);
    if (request == EVIOCGSW(sizeof(unsigned long))) {
        /* The switches of the lid, as a number in the device's file. */
        char text[16] = "";
        if (pread(fd, text, sizeof text - 1, 0) < 0) return -1;
        *(unsigned long *)argument = strtoul(text, NULL, 16);
        return 0;
    }
    if (request != EVIOCSFF) return __real_ioctl(fd, request, argument);
    struct ff_effect *effect = argument;
    note("kernel: rumble %u ms, strength %u", effect->replay.length, effect->u.rumble.strong_magnitude);
    effect->id = 3;
    return 0;
}

static int start_unit(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *unit, *mode;
    int rc = sd_bus_message_read(m, "ss", &unit, &mode);
    if (rc < 0) return rc;
    note("systemd: %s %s", unit, mode);
    return sd_bus_reply_method_return(m, "o", "/job/1");
}

static const sd_bus_vtable manager[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("StartUnit", "ss", "o", start_unit, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END
};

int audio_start(struct device *d)
{
    static sd_bus *bus;
    state_int(d, "volume_media", setting_get(d, "volume_media", 50));
    state_int(d, "call_audio", 0);
    if (getenv("NO_SYSTEMD")) return 0;
    int rc = sd_bus_open_system(&bus);
    if (rc >= 0) rc = sd_bus_attach_event(bus, d->event, 0);
    if (rc >= 0) rc = sd_bus_add_object_vtable(bus, NULL, "/org/freedesktop/systemd1",
                                               "org.freedesktop.systemd1.Manager", manager, NULL);
    return rc < 0 ? rc : sd_bus_request_name(bus, "org.freedesktop.systemd1", 0);
}

int audio_route(struct device *d, const char *route)
{
    note("audio: route %s", route);
    state_int(d, "route", !strcmp(route, "headset") ? DEVICE_HEADSET : DEVICE_SPEAKER);
    return 0;
}

int audio_call(struct device *d, const char *route)
{
    note("audio: call %s", route);
    state_int(d, "call_audio", strcmp(route, "off") != 0);
    return 0;
}

int audio_mic_mute(struct device *d, bool mute) { state_int(d, "mic_mute", mute); return 0; }

int audio_volume(struct device *d, const char *stream, int percent)
{
    char key[32];
    snprintf(key, sizeof key, "volume_%s", stream);
    setting_set(d, key, percent);
    state_int(d, key, percent);
    return 0;
}

int radio_start(struct device *d) { state_int(d, "radio_wifi", 1); return 0; }
int radio_set(struct device *d, const char *radio, bool on)
{
    char key[32];
    snprintf(key, sizeof key, "radio_%s", radio);
    state_int(d, key, on);
    return 0;
}

int time_by_hand(struct device *d, int64_t now) { state_int(d, "test_by_hand", now > 0); return 0; }
const char *radio_network(struct device *d) { return state_get(d, "wifi") == DEVICE_ONLINE ? "wlan0" : NULL; }
bool radio_clock_right(void) { return false; }

static unsigned scans;
int wifi_start(struct device *d) { state_string(d, "wifi_name", ""); return 0; }
int wifi_scan_start(struct device *d)
{
    ++scans;
    emit_changed(d, "WifiNetworksChanged");
    return 0;
}
int wifi_networks(struct device *d, sd_bus_message *reply)
{
    (void)d;
    int rc = sd_bus_message_open_container(reply, 'a', "(subbb)");
    for (unsigned i = 0; rc >= 0 && i < scans; ++i)
        rc = sd_bus_message_append(reply, "(subbb)", i ? "Café, upstairs" : "Home", 80 - i, 1, !i, 0);
    return rc < 0 ? rc : sd_bus_message_close_container(reply);
}
int wifi_join_network(struct device *d, const char *name, const char *password)
{
    note("wifi: password of %zu", password ? strlen(password) : 0);
    state_int(d, "wifi", password && strlen(password) < 8 ? DEVICE_WRONG_PASSWORD : DEVICE_ONLINE);
    state_string(d, "wifi_name", name);
    return 0;
}
int wifi_forget_network(struct device *d, const char *name) { (void)name; state_string(d, "wifi_name", ""); return 0; }
int hotspot_settings(struct device *d, const char *name, const char *password)
{
    setting_set_string(d, "hotspot_name", name);
    setting_set_string(d, "hotspot_password", password ? password : "");
    return 0;
}

int hotspot_read(struct device *d, char name[33], char password[64])
{
    if (!setting_string(d, "hotspot_name", name, 33)) strcpy(name, "OpenFlip");
    if (!setting_string(d, "hotspot_password", password, 64)) strcpy(password, "made up");
    return 0;
}

int bluetooth_start(struct device *d) { (void)d; return 0; }
int bluetooth_scan(struct device *d, bool on) { (void)on; emit_changed(d, "BluetoothDevicesChanged"); return 0; }
int bluetooth_devices(struct device *d, sd_bus_message *reply)
{
    (void)d;
    return sd_bus_message_append(reply, "a(ssbbb)", 1, "00:11:22:33:44:55",
                                 "A headset with a name of more than 32 bytes, é included", 1, 0, 1);
}
int bluetooth_pair(struct device *d, const char *address) { (void)d; (void)address; return -ENODEV; }
int bluetooth_connect(struct device *d, const char *address, bool connect)
{
    (void)address;
    state_int(d, "bluetooth_audio", connect);
    return 0;
}
int bluetooth_forget(struct device *d, const char *address) { (void)d; (void)address; return 0; }
