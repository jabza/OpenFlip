// Philips Hue lights with Bluetooth, without a bridge or an account.
//
// Reads answer at once. Commands only ask, and count as done until the light
// says otherwise. hue_update() returns true when there is something new to
// show. bluez.c does this through BlueZ. fake.c makes up a few lights for the
// PC and the browser.
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum {
    HUE_LIGHTS = 10, // As many as Philips allows without a bridge.
    HUE_NAME = 48    // Bytes including the terminator.
};

enum hue_bluetooth { HUE_STARTING, HUE_READY, HUE_OFF, HUE_ABSENT };
enum hue_bluetooth hue_bluetooth(void);

// CIE 1931 x and y times 10000. Both are 0 while the light is white.
struct hue_colour { int x, y; };
enum hue_state {
    HUE_CONNECTING,
    HUE_CONNECTED,
    HUE_AWAY,    // No answer. It may have no power. Tried again every few seconds.
    HUE_UNPAIRED // It or the phone forgot the other. It has to be added again.
};
struct hue_light {
    int id;      // Never 0. Stays the same until it's forgotten.
    char name[HUE_NAME];
    enum hue_state state;
    bool dims, warms, colours; // What it can do, known once it was connected.
    bool on;
    int brightness;            // 1 to 100
    int warmth;                // 0 is daylight, 100 is candle light.
    struct hue_colour colour;
};
int hue_lights(struct hue_light out[HUE_LIGHTS]);

// The Tool is in use. Connects to the lights. Call it with each key as well:
// without one for five minutes they are let go, such as in a closed phone.
void hue_open(void);
void hue_close(void); // Lets them go after some seconds.

// For one light, or for all with id 0. Each but the first also switches it on.
void hue_toggle(int id); // One that is still connecting does it then. All go off if any is on.
void hue_brightness(int id, int percent);
void hue_warmth(int id, int warmth);
void hue_colour(int id, struct hue_colour colour);

void hue_rename(int id, const char *name); // On this phone only
void hue_forget(int id);

// Looks for lights nearby and stops by itself after half a minute.
void hue_scan(bool on);
bool hue_scanning(void);
int hue_found(struct hue_light out[HUE_LIGHTS]); // Only id and name are filled in.
// Pairs with a found light. Then it's one of hue_lights() under the same id.
enum hue_adding {
    HUE_IDLE, HUE_ADDING, HUE_ADDED,
    HUE_REFUSED, // It belongs to another phone, or isn't ready to pair.
    HUE_FAILED   // Too far away, or something else went wrong.
};
void hue_add(int id);
enum hue_adding hue_adding(void); // How the last one went. A new search clears it.

// The shell's side, like phone_update() and phone_wait().
struct pollfd;
bool hue_update(int64_t now);
int hue_wait(struct pollfd *peer, int timeout, int64_t now);
