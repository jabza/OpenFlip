#include "fake.h"
#include <string.h>

#define COUNT(a) (sizeof (a) / sizeof *(a))

struct device_client { bool news; };
static struct device_client only;
struct device_state fake_device;
int fake_power;
int64_t fake_wake, fake_by_hand;

static const struct device_wifi around[] = {
    { "Home", 80, true, true, false }, { "Upstairs", 60, true, false, false }, { "Library guest", 55, false, false, false },
    { "The neighbours with a long name", 30, true, false, false }, { "Garage", 10, true, false, false }
};
static const struct device_bluetooth nearby[] = {
    { "00:00:5E:00:53:01", "Headphones", true, false, true }, { "00:00:5E:00:53:02", "Car", true, false, true },
    { "00:00:5E:00:53:03", "Kitchen speaker", false, false, true }, { "00:00:5E:00:53:04", "Keyboard", false, false, false }
};
static struct device_wifi networks[COUNT(around) + 1];
static struct device_bluetooth peers[COUNT(nearby)];
static struct device_vpn tunnels[4];
static size_t network_count, peer_count, tunnel_count;
static char hotspot_name[33], hotspot_password[64];
// What is on its way, and since when.
enum job { SCAN, JOIN, SEEK, LINK, TUNNEL, SHARE, JOBS };
static struct { bool on; int64_t since; } jobs[JOBS];
static char joining[33], linking[18];
static bool right, link_on;
static int64_t clock_now;

static void start(enum job job)
{
    jobs[job].on = true;
    jobs[job].since = clock_now;
    only.news = true;
}

static void copy(char *out, size_t size, const char *in)
{
    size_t n = strlen(in);
    if (n >= size) n = size - 1;
    memmove(out, in, n);
    out[n] = 0;
}

static struct device_wifi *network(const char *name)
{
    for (size_t i = 0; i < network_count; ++i) if (!strcmp(networks[i].name, name)) return &networks[i];
    return NULL;
}
static struct device_bluetooth *peer(const char *address)
{
    for (size_t i = 0; i < peer_count; ++i) if (!strcmp(peers[i].address, address)) return &peers[i];
    return NULL;
}

// The joined one first, then saved ones, then by strength.
static int rank(const struct device_wifi *n) { return n->joined * 1000 + n->saved * 500 + n->signal; }
static void sort(void)
{
    for (size_t i = 1; i < network_count; ++i)
        for (size_t j = i; j && rank(&networks[j]) > rank(&networks[j-1]); --j) {
            struct device_wifi n = networks[j];
            networks[j] = networks[j-1];
            networks[j-1] = n;
        }
}

static void join(struct device_wifi *n)
{
    for (size_t i = 0; i < network_count; ++i) networks[i].joined = false;
    fake_device.wifi = n ? DEVICE_ONLINE : DEVICE_ON;
    fake_device.wifi_signal = n ? n->signal : DEVICE_UNKNOWN;
    copy(fake_device.wifi_name, sizeof fake_device.wifi_name, n ? n->name : "");
    if (n) n->joined = n->saved = true;
    sort();
}

// As the service does it: flight mode beats all, and the hotspot beats Wi-Fi.
static void settle(void)
{
    const int *want = fake_device.radio;
    bool air = want[DEVICE_FLIGHT] != 1, share = air && want[DEVICE_HOTSPOT] == 1, wifi = air && !share && want[DEVICE_WIFI] == 1;
    if (!wifi) {
        network_count = 0;
        join(NULL);
        fake_device.wifi = DEVICE_OFF;
        jobs[SCAN].on = jobs[JOIN].on = false;
    } else if (!network_count && !jobs[SCAN].on) {
        fake_device.wifi = DEVICE_ON;
        start(SCAN);
    }
    bool bluetooth = air && want[DEVICE_BT] == 1;
    fake_device.bluetooth = bluetooth ? DEVICE_ON : DEVICE_OFF;
    if (!bluetooth) for (size_t i = 0; i < peer_count; ++i) peers[i].connected = false;
    if (share && fake_device.hotspot != DEVICE_ON) {
        fake_device.hotspot = DEVICE_STARTING;
        start(SHARE);
    } else if (!share) fake_device.hotspot = DEVICE_OFF;
    only.news = true;
}

struct device_client *fake_device_start(void)
{
    fake_device = DEVICE_STATE_UNKNOWN;
    fake_device.connected = true;
    fake_device.brightness = 10;
    fake_device.keypad_light = 1;
    fake_device.torch = fake_device.charging = fake_device.battery_low = fake_device.battery_critical = fake_device.battery_empty = 0;
    fake_device.battery = 74;
    for (int i = 0; i < DEVICE_RADIOS; ++i) fake_device.radio[i] = i == DEVICE_WIFI || i == DEVICE_BT || i == DEVICE_CELLULAR;
    fake_device.vpn = DEVICE_OFF;
    fake_power = 0;
    memset(jobs, 0, sizeof jobs);
    memcpy(networks, around, sizeof around);
    network_count = COUNT(around);
    memcpy(peers, nearby, sizeof nearby);
    peer_count = 2; // The others appear after a search
    tunnels[0] = (struct device_vpn){ "Home", false };
    tunnel_count = 1;
    join(&networks[0]);
    settle();
    return &only;
}

static bool done(enum job job, int64_t now)
{
    if (!jobs[job].on || now - jobs[job].since < 1500) return false;
    jobs[job].on = false;
    return only.news = true;
}

bool fake_device_tick(int64_t now)
{
    clock_now = now;
    if (done(SCAN, now) && !network_count) {
        memcpy(networks, around, sizeof around);
        network_count = COUNT(around);
        join(&networks[0]);
    }
    if (done(JOIN, now)) {
        struct device_wifi *n = network(joining);
        if (n && right) join(n);
        else fake_device.wifi = n ? DEVICE_WRONG_PASSWORD : DEVICE_FAILED;
    }
    if (done(SEEK, now)) peer_count = COUNT(nearby);
    struct device_bluetooth *p = peer(linking);
    if (done(LINK, now) && p) {
        p->paired = true;
        p->connected = link_on;
    }
    if (done(TUNNEL, now) && fake_device.vpn == DEVICE_JOINING) fake_device.vpn = DEVICE_ONLINE;
    if (done(SHARE, now) && fake_device.hotspot == DEVICE_STARTING) fake_device.hotspot = DEVICE_ON;
    bool waits = false;
    for (int i = 0; i < JOBS; ++i) waits |= jobs[i].on;
    return waits;
}

struct device_client *device_open(void) { return fake_device_start(); }
void device_close(struct device_client *c) { (void)c; }
bool device_update(struct device_client *c, struct device_state *state)
{
    struct device_state now = c ? fake_device : DEVICE_STATE_UNKNOWN;
    bool changed = (c && c->news) || memcmp(&now.battery, &state->battery, offsetof(struct device_state, wifi_name) -
                                            offsetof(struct device_state, battery)) ||
                   now.battery_empty != state->battery_empty || now.connected != state->connected;
    if (c) c->news = false;
    *state = now;
    return changed;
}
int device_poll(struct device_client *c, struct pollfd *peer, int timeout_ms)
{
    (void)c;
    *peer = (struct pollfd){ .fd = -1 };
    return timeout_ms;
}

static bool put(struct device_client *c, int *value, int to)
{
    if (c) *value = to;
    return c;
}
bool device_brightness(struct device_client *c, int level) { return put(c, &fake_device.brightness, level); }
bool device_keypad_light(struct device_client *c, bool on) { return put(c, &fake_device.keypad_light, on); }
bool device_torch(struct device_client *c, bool on) { return put(c, &fake_device.torch, on); }
bool device_volume(struct device_client *c, enum device_stream stream, int percent) { return put(c, &fake_device.volume[stream], percent); }
bool device_call_audio(struct device_client *c, int route) { return put(c, &fake_device.route, route); }
bool device_chat_audio(struct device_client *c, int route)
{
    return put(c, &fake_device.call_audio, route != DEVICE_UNKNOWN) &&
           put(c, &fake_device.route, fake_device.headset == 1 && route != DEVICE_SPEAKER ? DEVICE_HEADSET : route == DEVICE_UNKNOWN ? DEVICE_SPEAKER : route);
}
bool device_mic_mute(struct device_client *c, bool mute) { return put(c, &fake_device.mic_mute, mute); }
bool device_radio(struct device_client *c, enum device_radio radio, bool on)
{
    if (put(c, &fake_device.radio[radio], on)) settle();
    return c;
}
bool device_vibrate(struct device_client *c, unsigned on_ms, unsigned off_ms, unsigned repeats)
{
    (void)on_ms, (void)off_ms, (void)repeats;
    return c;
}
bool device_time(struct device_client *c, int64_t by_hand)
{
    if (c) fake_by_hand = by_hand;
    return c;
}
bool device_wake_at(struct device_client *c, int64_t unix_seconds)
{
    if (c) fake_wake = unix_seconds * 1000;
    return c;
}
bool device_power_off(struct device_client *c) { return put(c, &fake_power, 1); }
bool device_restart(struct device_client *c) { return put(c, &fake_power, 2); }
bool device_factory_reset(struct device_client *c) { return put(c, &fake_power, 3); }

bool device_wifi_scan(struct device_client *c)
{
    if (c && fake_device.wifi > DEVICE_OFF) start(SCAN);
    return c;
}
size_t device_wifi_list(struct device_client *c, struct device_wifi *out, size_t max)
{
    size_t n = !c ? 0 : network_count < max ? network_count : max;
    memcpy(out, networks, n * sizeof *out);
    return n;
}
bool device_wifi_join(struct device_client *c, const char *name, const char *password)
{
    if (!c) return false;
    join(NULL);
    copy(joining, sizeof joining, name);
    copy(fake_device.wifi_name, sizeof fake_device.wifi_name, name);
    right = !password || strcmp(password, "00000000");
    fake_device.wifi = DEVICE_JOINING;
    start(JOIN);
    return true;
}
bool device_wifi_forget(struct device_client *c, const char *name)
{
    struct device_wifi *n = network(name);
    if (!c || !n) return c;
    n->saved = false;
    if (n->joined) join(NULL);
    sort();
    return only.news = true;
}
bool device_hotspot(struct device_client *c, const char *name, const char *password)
{
    copy(hotspot_name, sizeof hotspot_name, name);
    copy(hotspot_password, sizeof hotspot_password, password ? password : "");
    return c;
}
bool device_hotspot_read(struct device_client *c, char name[33], char password[64])
{
    copy(name, 33, c ? hotspot_name : "");
    copy(password, 64, c ? hotspot_password : "");
    return c;
}

bool device_bluetooth_scan(struct device_client *c, bool on)
{
    if (c && on && fake_device.bluetooth == DEVICE_ON) start(SEEK);
    return c;
}
size_t device_bluetooth_list(struct device_client *c, struct device_bluetooth *out, size_t max)
{
    size_t n = !c || fake_device.bluetooth != DEVICE_ON ? 0 : peer_count < max ? peer_count : max;
    memcpy(out, peers, n * sizeof *out);
    return n;
}
bool device_bluetooth_connect(struct device_client *c, const char *address, bool connect)
{
    if (!c) return false;
    copy(linking, sizeof linking, address);
    link_on = connect;
    start(LINK);
    return true;
}
bool device_bluetooth_pair(struct device_client *c, const char *address) { return device_bluetooth_connect(c, address, true); }
bool device_bluetooth_forget(struct device_client *c, const char *address)
{
    struct device_bluetooth *p = peer(address);
    if (c && p) p->paired = p->connected = false;
    only.news = true;
    return c;
}

static struct device_vpn *tunnel(const char *name)
{
    for (size_t i = 0; i < tunnel_count; ++i) if (!strcmp(tunnels[i].name, name)) return &tunnels[i];
    return NULL;
}
size_t device_vpn_list(struct device_client *c, struct device_vpn *out, size_t max)
{
    size_t n = !c ? 0 : tunnel_count < max ? tunnel_count : max;
    memcpy(out, tunnels, n * sizeof *out);
    return n;
}
bool device_vpn_add(struct device_client *c, const char *name, const char *config)
{
    if (!c || !strstr(config, "[Interface]") || (!tunnel(name) && tunnel_count == COUNT(tunnels))) return false;
    if (!tunnel(name)) copy(tunnels[tunnel_count++].name, sizeof tunnels->name, name);
    return only.news = true;
}
bool device_vpn_switch(struct device_client *c, const char *name, bool on)
{
    struct device_vpn *v = tunnel(name);
    if (!c || !v) return false;
    for (size_t i = 0; i < tunnel_count; ++i) tunnels[i].on = false;
    v->on = on;
    fake_device.vpn = on ? DEVICE_JOINING : DEVICE_OFF;
    copy(fake_device.vpn_name, sizeof fake_device.vpn_name, on ? name : "");
    start(TUNNEL);
    return true;
}
bool device_vpn_forget(struct device_client *c, const char *name)
{
    struct device_vpn *v = tunnel(name);
    if (!c || !v) return false;
    if (v->on) device_vpn_switch(c, name, false);
    size_t i = (size_t)(v - tunnels);
    memmove(v, v + 1, (--tunnel_count - i) * sizeof *v);
    return only.news = true;
}
static bool placed;
static struct device_position place;
void fake_device_place(const struct device_position *now)
{
    placed = now;
    if (now) place = *now;
}
bool device_location(struct device_client *c, bool on) { (void)on; return c; }
bool device_position(struct device_client *c, struct device_position *out)
{
    (void)c;
    if (placed) *out = place;
    return placed;
}
int device_inhibit(struct device_client *c, const char *why) { (void)c, (void)why; return -1; }
