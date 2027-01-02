/* Built twice: with client.c against the running service, and with
 * client-stub.c, where every answer is unknown and every request refused. */
#include "client.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static bool wait_for(struct device_client *c, struct device_state *s, int *field, int value)
{
    for (int i = 0; i < 500; ++i) {
        device_update(c, s);
        if (*field == value) return true;
        struct pollfd peer[2] = {{.fd = -1}, {.fd = -1}};
        int ms = device_poll(c, peer, 10);
        poll(peer, 2, ms);
    }
    return false;
}

static void offline(struct device_client *c)
{
    struct device_state s = DEVICE_STATE_UNKNOWN;
    struct pollfd peer;
    struct device_wifi wifi[2];
    struct device_bluetooth bluetooth[2];
    assert(!device_update(c, &s) && !s.connected && s.battery == -1 && s.radio[DEVICE_HOTSPOT] == -1);
    s.battery = 50;
    assert(device_update(c, &s) && s.battery == -1);
    assert(device_poll(c, &peer, -1) == -1 && peer.fd == -1 && device_poll(c, &peer, 7) == 7);
    assert(!device_brightness(c, 5) && !device_keypad_light(c, true) && !device_torch(c, true));
    assert(!device_vibrate(c, 100, 0, 1) && !device_volume(c, DEVICE_RING, 50));
    assert(!device_call_audio(c, DEVICE_EARPIECE) && !device_mic_mute(c, true));
    assert(!device_radio(c, DEVICE_WIFI, true) && !device_wake_at(c, 2000000000));
    assert(!device_power_off(c) && !device_restart(c) && !device_factory_reset(c));
    assert(!device_wifi_scan(c) && !device_wifi_list(c, wifi, 2) && !device_wifi_join(c, "a", NULL));
    assert(!device_wifi_forget(c, "a") && !device_hotspot(c, "a", "b"));
    assert(!device_bluetooth_scan(c, true) && !device_bluetooth_list(c, bluetooth, 2));
    assert(!device_bluetooth_pair(c, "a") && !device_bluetooth_connect(c, "a", true));
    char name[33], password[64];
    struct device_vpn vpn[2];
    struct device_position place;
    assert(!device_hotspot_read(c, name, password) && !*name && !*password);
    assert(!device_vpn_list(c, vpn, 2) && !device_vpn_add(c, "a", "b") && !device_vpn_switch(c, "a", true));
    assert(!device_vpn_forget(c, "a") && !device_position(c, &place));
    assert(!device_bluetooth_forget(c, "a") && device_inhibit(c, "test") == -1);
    device_close(c);
}

int main(int argc, char **argv)
{
    offline(NULL);
    if (argc > 1 && !strcmp(argv[1], "stub")) {
        offline(device_open());
        puts("OPENFLIP_DEVICE_STUB_OK");
        return 0;
    }
    struct device_state s = DEVICE_STATE_UNKNOWN;
    struct device_client *c = device_open();
    int connected = 0;
    for (int i = 0; i < 500 && !connected; ++i) {
        struct pollfd peer;
        device_update(c, &s);
        connected = s.connected;
        int ms = device_poll(c, &peer, 10);
        if (!connected) poll(&peer, 1, ms);
    }
    assert(connected);
    assert(device_brightness(c, 3) && wait_for(c, &s, &s.brightness, 3));
    assert(device_volume(c, DEVICE_RING, 400) && wait_for(c, &s, &s.volume[DEVICE_RING], 100));
    assert(device_wifi_join(c, "Home", "not a secret") && wait_for(c, &s, &s.wifi, DEVICE_ONLINE));
    assert(!strcmp(s.wifi_name, "Home"));
    char name[33], password[64];
    assert(device_hotspot(c, "My phone", "twelve bytes") && device_hotspot_read(c, name, password));
    assert(!strcmp(name, "My phone") && !strcmp(password, "twelve bytes"));
    assert(!device_vpn_switch(NULL, "x", true));
    int fd = device_inhibit(c, "client test");
    assert(fd >= 0);
    close(fd);
    device_close(c);
    puts("OPENFLIP_DEVICE_CLIENT_OK");
}
