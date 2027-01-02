#include "hardware.h"
#include "lang.h"
#include "notices.h"
#include "platform.h"
#include "text.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

struct device_client *os_device;
struct device_state os_hardware = DEVICE_STATE_UNKNOWN;

bool radio_on(enum device_radio radio) { return os_hardware.radio[radio] == 1; }
void radio_set(enum device_radio radio, bool on) { device_radio(os_device, radio, on); }
const char *hardware_missing(void) { return os_hardware.connected ? NULL : N_("Not available yet"); }
const char *radio_missing(void) { return radio_on(DEVICE_FLIGHT) ? N_("Turn flight mode off first") : hardware_missing(); }

void hardware_setting(enum setting id, int value)
{
    if (id == SET_brightness) device_brightness(os_device, value);
    else if (id == SET_keypad_light) device_keypad_light(os_device, value);
    else if (id == SET_media_volume) device_volume(os_device, DEVICE_MEDIA, value);
    else if (id == SET_time_auto) device_time(os_device, value ? 0 : time(NULL));
}

static bool bright;

void hardware_bright(bool on)
{
    if (on == bright) return;
    bright = on;
    device_brightness(os_device, on ? 14 : setting(SET_brightness));
}

static void tell_volumes(void)
{
    hardware_setting(SET_media_volume, setting(SET_media_volume));
    device_volume(os_device, DEVICE_RING, 100); // The player scales each tone itself
}

static void tell_all(void)
{
    static const enum setting ours[] = { SET_brightness, SET_keypad_light, SET_time_auto };
    for (size_t i = 0; i < sizeof ours / sizeof *ours; ++i) hardware_setting(ours[i], setting(ours[i]));
    bright = false;
    tell_volumes();
}

// Once at 15 percent and once more at 5. It goes when the charger is in.
static void warn_of_battery(int64_t now)
{
    static int told;
    int level = os_hardware.battery_critical == 1 ? 2 : os_hardware.battery_low == 1;
    if (level > told) {
        struct notice n = { .key = "battery", .when = wall_clock(now) };
        COPY(n.title, level > 1 ? T("Battery almost empty") : T("Battery low"));
        if (os_hardware.battery >= 0) snprintf(n.text, sizeof n.text, T("%d%% left. Plug in the charger."), os_hardware.battery);
        notice_post(&n);
    } else if (!level && told) notice_clear("battery");
    told = level;
}

enum { PLACE_MS = 10000 };
static int64_t place_until, ticked;

bool place_get(struct position *out)
{
    if (!place_until) device_location(os_device, true);
    place_until = ticked + PLACE_MS;
    struct device_position p;
    if (!device_position(os_device, &p)) return false;
    int64_t age = wall_clock(ticked) - p.time * 1000;
    *out = (struct position){ p.latitude, p.longitude, p.accuracy, age > 0 ? age : 0 };
    return true;
}

bool place_lost(void) { return os_hardware.location == DEVICE_FAILED; }

bool hardware_tick(int64_t now)
{
    ticked = now;
    if (place_until && now >= place_until) {
        device_location(os_device, false);
        place_until = 0;
    }
    bool was = os_hardware.connected, silent = os_hardware.volume[DEVICE_MEDIA] < 0;
    if (!device_update(os_device, &os_hardware)) return false;
    if (os_hardware.connected && !was) tell_all();
    // The sound comes some seconds after the service, and takes no volume before.
    else if (silent && os_hardware.volume[DEVICE_MEDIA] >= 0) tell_volumes();
    warn_of_battery(now);
    const struct device_state *h = &os_hardware;
    ui_status.torch = h->torch == 1;
    ui_status.bluetooth = h->bluetooth == DEVICE_ON || h->bluetooth == DEVICE_ONLINE;
    ui_status.wifi = h->wifi == DEVICE_ONLINE ? h->wifi_signal >= 67 ? 3 : h->wifi_signal >= 34 ? 2 : 1 : -1;
    return true;
}

bool hardware_empty(void) { return os_hardware.battery_empty == 1; }
void hardware_empty_draw(void)
{
    ui_empty(UI_ICON_BATTERY, "Battery empty", T("The phone turns off in a moment. Plug it in to keep it on."));
}
