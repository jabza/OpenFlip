// The phone's hardware as the screens see it. The shell opens the client, and
// without one every reading is unknown and every wish is refused.
#pragma once
#include "device/client.h"
#include "settings.h"

extern struct device_client *os_device;
extern struct device_state os_hardware;  // As of the last tick

bool radio_on(enum device_radio radio);  // What the owner wants, kept by the service
void radio_set(enum device_radio radio, bool on);
// Why a row about it can't be used now, or NULL.
const char *hardware_missing(void);
const char *radio_missing(void);         // Also in flight mode

// Where the phone is, from satellites, radio masts or Wi-Fi nearby. Never waits.
// Each call keeps the receiver on for another ten seconds, so nobody has to
// switch it off. False if the phone doesn't know. Age says how many ms ago it
// was there.
struct position { double latitude, longitude, metres; int64_t age; };
bool place_get(struct position *out);
bool place_lost(void);                  // It looks for the place, and can't find it

bool hardware_tick(int64_t now);         // True if something changed
void hardware_setting(enum setting id, int value); // Brightness, sound and the clock, from the settings' listener
void hardware_bright(bool on);            // Full light for now, whatever the setting
bool hardware_empty(void);               // The phone is about to turn itself off
void hardware_empty_draw(void);
