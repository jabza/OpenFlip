#pragma once
/* Shared only by radio.c, wifi.c and bluetooth.c. */
#include "client.h"
#include "module.h"

/* radio.c starts and stops units. It tells the module what became of its
 * unit: DEVICE_STARTING, DEVICE_ON (running), DEVICE_FAILED or DEVICE_OFF.
 * From DEVICE_ON the module publishes its own state. */
void wifi_unit(struct device *, int link);
void hotspot_unit(struct device *, int link);
void bluetooth_unit(struct device *, int link);

/* Not reachable over Device1 yet. The passwords never enter the state. */
int hotspot_read(struct device *, char name[33], char password[64]);
int mobile_data(struct device *, bool on, bool roaming);
int mobile_apn(struct device *, const char *apn, const char *user, const char *password); /* "" chooses by SIM */
