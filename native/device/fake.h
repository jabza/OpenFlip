// Hardware that doesn't exist, behind client.h. For the PC, the simulator and
// the tests. Nothing here reaches a device or a network.
#pragma once
#include "client.h"

// Some networks around, headphones, a car and one VPN. Wi-Fi and Bluetooth are
// on. A network password of zeros is wrong.
struct device_client *fake_device_start(void);
bool fake_device_tick(int64_t now); // True while something is about to change
extern struct device_state fake_device; // Change it as the hardware would
extern int64_t fake_wake;           // The wall time in ms to wake at, or 0
extern int64_t fake_by_hand;        // The time the owner set, in seconds, or 0 if the networks do
extern int fake_power;              // 1 off, 2 restart, 3 erase were asked for
// Where the phone is, or NULL if it doesn't know. Weak, because the self-test is
// also part of the program for the phone, which has no such place.
__attribute__((weak)) void fake_device_place(const struct device_position *);
