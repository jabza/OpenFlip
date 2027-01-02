#pragma once
/* The shell's and the phone service's view of the hardware. Everything here
 * talks to openflip-device (org.openflip.Device1 on the system bus). No
 * caller opens a device node. Single-threaded, non-blocking, no callbacks:
 * use the same update/poll pattern as phone/client.h.
 *
 * A build without a system bus (the simulator, the static test kit) links
 * client-stub.c instead. Every value then reads as unavailable. */
#include <poll.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DEVICE_UNKNOWN (-1) /* not present, not ready, or never reported */

enum device_route { DEVICE_SPEAKER, DEVICE_EARPIECE, DEVICE_HEADSET, DEVICE_BLUETOOTH };
enum device_stream { DEVICE_MEDIA, DEVICE_RING, DEVICE_CALL, DEVICE_STREAMS };
enum device_radio { DEVICE_WIFI, DEVICE_BT, DEVICE_CELLULAR, DEVICE_FLIGHT, DEVICE_HOTSPOT, DEVICE_RADIOS };
/* WRONG_PASSWORD, NO_ADDRESS and FAILED describe the last attempt to join. */
enum device_link { DEVICE_OFF, DEVICE_STARTING, DEVICE_ON, DEVICE_JOINING, DEVICE_ONLINE,
                   DEVICE_WRONG_PASSWORD, DEVICE_NO_ADDRESS, DEVICE_FAILED };

/* Integers are DEVICE_UNKNOWN until the service has a real reading. Flags are
 * 0, 1 or DEVICE_UNKNOWN, so a settings row can grey out instead of lying. */
struct device_state {
    bool connected;                 /* the service answers on the bus */
    int battery;                    /* percent */
    int charging, full;
    int battery_low, battery_critical; /* 15 and 5 percent, off while charging */
    int battery_deci_c;             /* tenths of a degree */
    int brightness;                 /* 1..14 */
    int keypad_light, torch;
    int volume[DEVICE_STREAMS];     /* 0..100 */
    int route;                      /* enum device_route in use now */
    int headset, bluetooth_audio;   /* plugged in, connected */
    int mic_mute, call_audio;
    int radio[DEVICE_RADIOS];       /* wanted state, kept over a restart */
    int wifi, bluetooth, cellular, hotspot; /* enum device_link, what it reached */
    char wifi_name[33];
    int wifi_signal;                /* 0..100 */
    int card, card_free_mb, card_mb; /* memory card present, MiB */
    int data_free_mb, data_mb;
    int wake_reason;                /* reserved, DEVICE_UNKNOWN */
    int battery_empty;              /* 1: the phone turns itself off within 30 s unless plugged in */
    int vpn;                        /* enum device_link */
    char vpn_name[33];              /* the tunnel switched on, also while it waits for a network */
    int location;                   /* enum device_link: STARTING looks for a place, ONLINE has one */
    int charge_stop;                /* a cable is in, but the battery is 1: too cold, 2: too hot */
    int location_lookup;            /* 1: an online service may be asked about unknown Wi-Fi routers and masts */
};
/* Start from this, so the first update reports only what is really known. */
#define DEVICE_STATE_UNKNOWN ((struct device_state){ \
    .battery = -1, .charging = -1, .full = -1, .battery_low = -1, .battery_critical = -1, \
    .battery_deci_c = -1, .brightness = -1, .keypad_light = -1, .torch = -1, \
    .volume = {-1, -1, -1}, .route = -1, .headset = -1, .bluetooth_audio = -1, \
    .mic_mute = -1, .call_audio = -1, .radio = {-1, -1, -1, -1, -1}, \
    .wifi = -1, .bluetooth = -1, .cellular = -1, .hotspot = -1, .wifi_signal = -1, \
    .card = -1, .card_free_mb = -1, .card_mb = -1, .data_free_mb = -1, .data_mb = -1, \
    .wake_reason = -1, \
    .battery_empty = -1, .vpn = -1, .location = -1, .charge_stop = -1, .location_lookup = -1})

struct device_wifi { char name[33]; int signal; bool secured, saved, joined; };
struct device_bluetooth { char address[18], name[33]; bool paired, connected, audio; };
struct device_vpn { char name[33]; bool on; };
struct device_position {
    double latitude, longitude;     /* degrees, WGS 84 */
    double accuracy;                /* metres, 68 percent */
    int64_t time;                   /* when it was measured, Unix seconds */
};

struct device_client;
struct device_client *device_open(void);
void device_close(struct device_client *client);
/* Bounded work. True when *state changed. A NULL client reports everything unknown.
 * Also true when a Wi-Fi or Bluetooth list you read earlier has new contents. */
bool device_update(struct device_client *client, struct device_state *state);
/* Before sleeping, poll *peer and use the returned timeout. */
int device_poll(struct device_client *client, struct pollfd *peer, int timeout_ms);

/* Requests are fire and forget: the answer is the next state. They return
 * false only when the request could not be queued. */
bool device_brightness(struct device_client *, int level);      /* 1..14, kept */
bool device_keypad_light(struct device_client *, bool on);      /* kept */
bool device_torch(struct device_client *, bool on);            /* off by itself after 10 minutes, then torch reads 0 */
bool device_vibrate(struct device_client *, unsigned on_ms, unsigned off_ms, unsigned repeats); /* 0 stops */
bool device_volume(struct device_client *, enum device_stream, int percent); /* kept */
bool device_call_audio(struct device_client *, int route);      /* enum device_route, or DEVICE_UNKNOWN to end */
bool device_mic_mute(struct device_client *, bool mute);
bool device_radio(struct device_client *, enum device_radio, bool on); /* kept */
/* Who sets the clock, kept. 0: the networks. Else the owner just did, to this
 * Unix time in seconds, and no network changes it. */
bool device_time(struct device_client *, int64_t by_hand);
bool device_wake_at(struct device_client *, int64_t unix_seconds);     /* 0 clears */
bool device_power_off(struct device_client *);
bool device_restart(struct device_client *);
bool device_factory_reset(struct device_client *);

/* Lists are copied out of the last scan. They return the number of entries. */
bool device_wifi_scan(struct device_client *);
size_t device_wifi_list(struct device_client *, struct device_wifi *out, size_t max);
bool device_wifi_join(struct device_client *, const char *name, const char *password); /* NULL password: saved or open */
bool device_wifi_forget(struct device_client *, const char *name);
bool device_hotspot(struct device_client *, const char *name, const char *password); /* settings only, kept */
bool device_bluetooth_scan(struct device_client *, bool on);
size_t device_bluetooth_list(struct device_client *, struct device_bluetooth *out, size_t max);
bool device_bluetooth_pair(struct device_client *, const char *address);
bool device_bluetooth_connect(struct device_client *, const char *address, bool connect);
bool device_bluetooth_forget(struct device_client *, const char *address);

/* The hotspot's settings, for the settings page and its QR code. Waits for the
 * reply, at most 200 ms. False when there is none. */
bool device_hotspot_read(struct device_client *, char name[33], char password[64]);

/* VPN tunnels are WireGuard. The configuration is the text of a .conf file,
 * which is also what a WireGuard QR code holds. One tunnel at a time. */
size_t device_vpn_list(struct device_client *, struct device_vpn *out, size_t max);
bool device_vpn_add(struct device_client *, const char *name, const char *config); /* replaces that name */
bool device_vpn_switch(struct device_client *, const char *name, bool on);         /* kept */
bool device_vpn_forget(struct device_client *, const char *name);

/* Ask the owner first. The phone looks for its place only while somebody wants
 * it, and stops when this client switches it off or goes away. Wi-Fi and masts
 * give a rough place within seconds. The satellites need open sky. */
bool device_location(struct device_client *, bool on);
/* The latest position, also the last known one right after switching it on.
 * False when there is none. Look again whenever device_update returns true. */
bool device_position(struct device_client *, struct device_position *out);
bool device_location_lookup(struct device_client *, bool on);      /* kept */
bool device_location_forget(struct device_client *);               /* all it keeps about places */

/* Hold off suspend while the descriptor is open. -1 on failure. This one
 * call waits for its reply, at most 200 ms. It outlives a restart of the service.
 * The shell holds one while a screen is lit: blank first, then close it. */
int device_inhibit(struct device_client *, const char *why);
