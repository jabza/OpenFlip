// Pages for the radios: Wi-Fi networks, Bluetooth devices and the VPN.
#pragma once
#include "app.h"

// For the rows in Settings.
const char *wifi_tag(void);
const char *bluetooth_tag(void);
const char *vpn_tag(void);
extern const struct app wifi_app, bluetooth_app, vpn_app;
