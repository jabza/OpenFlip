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
extern int fake_power;              // 1 off, 2 restart, 3 erase were asked for
