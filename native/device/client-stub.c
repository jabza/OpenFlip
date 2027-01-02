/* For builds without a system bus: the simulator and the static test kit.
 * Same calls as client.c. Every reading is unknown, every request refused. */
#include "client.h"
#include <string.h>

static bool same(const struct device_state *a, const struct device_state *b)
{
    /* Two runs of plain ints. Comparing the whole struct would include padding. */
    return a->connected == b->connected && !strcmp(a->wifi_name, b->wifi_name) &&
           !memcmp(&a->battery, &b->battery, offsetof(struct device_state, wifi_name) -
                   offsetof(struct device_state, battery)) &&
           !memcmp(&a->wifi_signal, &b->wifi_signal, offsetof(struct device_state, battery_empty) +
                   sizeof a->battery_empty - offsetof(struct device_state, wifi_signal)) &&
           a->vpn == b->vpn && a->location == b->location && a->charge_stop == b->charge_stop &&
           a->location_lookup == b->location_lookup &&
           !strcmp(a->vpn_name, b->vpn_name);
}

struct device_client *device_open(void) { return NULL; }
void device_close(struct device_client *c) { (void)c; }

bool device_update(struct device_client *c, struct device_state *state)
{
    (void)c;
    struct device_state unknown = DEVICE_STATE_UNKNOWN;
    bool changed = !same(state, &unknown);
    *state = unknown;
    return changed;
}

int device_poll(struct device_client *c, struct pollfd *peer, int timeout_ms)
{
    (void)c;
    *peer = (struct pollfd){.fd = -1};
    return timeout_ms;
}

bool device_brightness(struct device_client *c, int level) { (void)c; (void)level; return false; }
bool device_keypad_light(struct device_client *c, bool on) { (void)c; (void)on; return false; }
bool device_torch(struct device_client *c, bool on) { (void)c; (void)on; return false; }
bool device_vibrate(struct device_client *c, unsigned on_ms, unsigned off_ms, unsigned repeats)
{
    (void)c; (void)on_ms; (void)off_ms; (void)repeats;
    return false;
}
bool device_volume(struct device_client *c, enum device_stream stream, int percent)
{
    (void)c; (void)stream; (void)percent;
    return false;
}
bool device_call_audio(struct device_client *c, int route) { (void)c; (void)route; return false; }
bool device_mic_mute(struct device_client *c, bool mute) { (void)c; (void)mute; return false; }
bool device_radio(struct device_client *c, enum device_radio radio, bool on)
{
    (void)c; (void)radio; (void)on;
    return false;
}
bool device_time(struct device_client *c, int64_t by_hand) { (void)c; (void)by_hand; return false; }
bool device_wake_at(struct device_client *c, int64_t when) { (void)c; (void)when; return false; }
bool device_power_off(struct device_client *c) { (void)c; return false; }
bool device_restart(struct device_client *c) { (void)c; return false; }
bool device_factory_reset(struct device_client *c) { (void)c; return false; }

bool device_wifi_scan(struct device_client *c) { (void)c; return false; }
size_t device_wifi_list(struct device_client *c, struct device_wifi *out, size_t max)
{
    (void)c; (void)out; (void)max;
    return 0;
}
bool device_wifi_join(struct device_client *c, const char *name, const char *password)
{
    (void)c; (void)name; (void)password;
    return false;
}
bool device_wifi_forget(struct device_client *c, const char *name) { (void)c; (void)name; return false; }
bool device_hotspot(struct device_client *c, const char *name, const char *password)
{
    (void)c; (void)name; (void)password;
    return false;
}
bool device_bluetooth_scan(struct device_client *c, bool on) { (void)c; (void)on; return false; }
size_t device_bluetooth_list(struct device_client *c, struct device_bluetooth *out, size_t max)
{
    (void)c; (void)out; (void)max;
    return 0;
}
bool device_bluetooth_pair(struct device_client *c, const char *address)
{
    (void)c; (void)address;
    return false;
}
bool device_bluetooth_connect(struct device_client *c, const char *address, bool connect)
{
    (void)c; (void)address; (void)connect;
    return false;
}
bool device_bluetooth_forget(struct device_client *c, const char *address)
{
    (void)c; (void)address;
    return false;
}
bool device_hotspot_read(struct device_client *c, char name[33], char password[64])
{
    (void)c;
    name[0] = password[0] = 0;
    return false;
}
size_t device_vpn_list(struct device_client *c, struct device_vpn *out, size_t max)
{
    (void)c; (void)out; (void)max;
    return 0;
}
bool device_vpn_add(struct device_client *c, const char *name, const char *config)
{
    (void)c; (void)name; (void)config;
    return false;
}
bool device_vpn_switch(struct device_client *c, const char *name, bool on)
{
    (void)c; (void)name; (void)on;
    return false;
}
bool device_vpn_forget(struct device_client *c, const char *name) { (void)c; (void)name; return false; }
bool device_location(struct device_client *c, bool on) { (void)c; (void)on; return false; }
bool device_position(struct device_client *c, struct device_position *out) { (void)c; (void)out; return false; }
bool device_location_lookup(struct device_client *c, bool on) { (void)c; (void)on; return false; }
bool device_location_forget(struct device_client *c) { (void)c; return false; }
int device_inhibit(struct device_client *c, const char *why) { (void)c; (void)why; return -1; }
