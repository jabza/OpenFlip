#pragma once
/* openflip-device is one sd-event loop. Each hardware area is one module that
 * owns its files and sockets and reports what it knows through state_*().
 * A module whose hardware is missing starts anyway and reports nothing. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <systemd/sd-bus.h>
#include <systemd/sd-event.h>

struct device {
    sd_event *event;
    sd_bus *bus;
    const char *sysfs, *dev;    /* "/sys" and "/dev", or a fixture tree in tests */
    const char *state_dir;      /* settings that survive a restart, private 0700 */
};

/* Publish one value. Only a change reaches the bus, once per loop turn. */
void state_int(struct device *, const char *key, int value);
void state_string(struct device *, const char *key, const char *value);
int state_get(struct device *, const char *key); /* DEVICE_UNKNOWN when never set */

/* Small kept settings: "key value" in state_dir, written atomically. */
int setting_get(struct device *, const char *key, int fallback);
void setting_set(struct device *, const char *key, int value);
bool setting_string(struct device *, const char *key, char *out, size_t size);
void setting_set_string(struct device *, const char *key, const char *value);

/* One short attribute below device->sysfs. Return 0, or -errno. */
int attr_read(struct device *, const char *path, char *out, size_t size);
int attr_write(struct device *, const char *path, const char *value);

/* start returns 0, or -errno only for a programming error. Missing hardware is not one. */
int battery_start(struct device *);   /* battery.c */
int lights_start(struct device *);    /* lights.c: brightness, keypad light, torch, vibrator */
void lights_vibrate(struct device *, unsigned on_ms, unsigned off_ms, unsigned repeats);
int lights_set(struct device *, const char *what, int value); /* brightness, keypad_light, torch */
int power_start(struct device *);     /* power.c: suspend, inhibitors, wake time, power off */
int power_inhibit(struct device *, const char *why); /* returns a descriptor to pass on, or -errno */
int power_wake_at(struct device *, int64_t unix_seconds);
int power_down(struct device *, const char *how); /* poweroff, reboot, factory-reset */
int storage_start(struct device *);   /* storage.c: memory card, free space */

int audio_start(struct device *);     /* audio.c */
int audio_route(struct device *, const char *route);  /* media and ring output */
int audio_call(struct device *, const char *route);   /* "off" ends the voice path */
int audio_mic_mute(struct device *, bool mute);
int audio_volume(struct device *, const char *stream, int percent);

int radio_start(struct device *);     /* radio.c: which processors and services run */
int radio_set(struct device *, const char *radio, bool on);
int time_by_hand(struct device *, int64_t now); /* the owner's time, or 0: the networks set it again */
void radio_sound_lost(void);          /* the sound card went, and it goes with the modem's processor */
int wifi_start(struct device *);      /* wifi.c: wpa_supplicant control sockets */
int wifi_scan_start(struct device *);
int wifi_networks(struct device *, sd_bus_message *reply); /* appends a(subbb): name signal secured saved joined */
int wifi_join_network(struct device *, const char *name, const char *password);
int wifi_forget_network(struct device *, const char *name);
int hotspot_settings(struct device *, const char *name, const char *password);
int bluetooth_start(struct device *); /* bluetooth.c: BlueZ over D-Bus */
int bluetooth_scan(struct device *, bool on);
int bluetooth_devices(struct device *, sd_bus_message *reply); /* appends a(ssbbb): address name paired connected audio */
int bluetooth_pair(struct device *, const char *address);
int bluetooth_connect(struct device *, const char *address, bool connect);
int bluetooth_forget(struct device *, const char *address);

int vpn_start(struct device *);       /* vpn.c: one WireGuard tunnel */
void vpn_check(struct device *);      /* the network may have come, gone or changed */
int vpn_list(struct device *, sd_bus_message *reply); /* appends a(sb): name on */
int vpn_add(struct device *, const char *name, const char *config, char why[96]); /* -EINVAL explains itself */
int vpn_switch(struct device *, const char *name, bool on);
int vpn_forget(struct device *, const char *name);

int location_start(struct device *);  /* location.c */
void location_check(struct device *); /* the network, the modem or a wish may have changed */
void location_pause(struct device *, bool); /* before sleep, and after it */
void location_stop(struct device *);
int location_want(struct device *, sd_bus_message *caller, bool on);
int location_position(struct device *, sd_bus_message *caller, sd_bus_message *reply); /* appends bdddx */

int location_lookup(struct device *, bool on); /* whether the online service may be asked */
int location_forget(struct device *); /* the last place, and the routers and masts it learned */

/* Modules announce a changed list without putting it in the state. */
void emit_changed(struct device *, const char *signal); /* such as WifiNetworksChanged */
