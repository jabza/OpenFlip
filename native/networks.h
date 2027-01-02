// Pages for the radios: Wi-Fi networks, Bluetooth devices and the VPN.
#pragma once
#include "app.h"
#include <stddef.h>

// For the rows in Settings.
const char *wifi_tag(void);
const char *bluetooth_tag(void);
const char *vpn_tag(void);
extern const struct app wifi_app, bluetooth_app, vpn_app;

// While true, Wi-Fi waits for a QR code. The shell owns the camera: it paints
// the view over the frame and hands over what it read, or no data if the
// camera failed. Check that the page is in front before opening the camera.
bool wifi_scanning(void);
void wifi_scanned(const void *data, size_t size);
// After open(), for a code that QR Scanner read. Back returns there.
void wifi_ask(const void *data, size_t size);
