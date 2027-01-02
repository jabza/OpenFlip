#pragma once
/* Shared only by radio.c, wifi.c, bluetooth.c, vpn.c and the files of the location. */
#include "client.h"
#include "module.h"

/* radio.c starts and stops units. It tells the module what became of its
 * unit: DEVICE_STARTING, DEVICE_ON (running), DEVICE_FAILED or DEVICE_OFF.
 * From DEVICE_ON the module publishes its own state. */
void wifi_unit(struct device *, int link);
void hotspot_unit(struct device *, int link);
void bluetooth_unit(struct device *, int link);

/* The password never enters the state. */
int hotspot_read(struct device *, char name[33], char password[64]);

#ifndef NETWORK_DIR
#define NETWORK_DIR "/run/systemd/network"
#endif

const char *radio_network(struct device *); /* the interface to the internet, NULL without one */
bool radio_clock_right(void);               /* the time came from the internet, so it's right to a second */
