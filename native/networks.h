// Wi-Fi networks as the owner sees them. Whoever has the radio keeps os_wifi
// up to date and sets os_wifi_ask. Without it, the page says so.
#pragma once
#include "app.h"

enum wifi_lock { WIFI_OPEN, WIFI_PASSWORD, WIFI_LOGIN }; // LOGIN wants a user name, which we can't do
enum wifi_problem { WIFI_FINE, WIFI_WRONG_PASSWORD, WIFI_FAILED };
struct wifi_network {
    char name[33];
    int bars;            // 0 to 3
    enum wifi_lock lock;
    bool saved, connected;
};
struct wifi_view {
    bool known, searching;
    int count;           // The connected one first, then saved ones, then by strength
    struct wifi_network list[24];
    char tried[33];      // Joining this one, or how that ended
    bool joining;
    enum wifi_problem problem;
};
extern struct wifi_view os_wifi;

enum wifi_ask { WIFI_SCAN, WIFI_JOIN, WIFI_FORGET };
// A NULL password means the saved one, or none. On and off is SET_wifi.
extern void (*os_wifi_ask)(enum wifi_ask ask, const char *name, const char *password);

const char *wifi_tag(void);      // For the row in Settings
extern const struct app wifi_app;

// Only for the simulator and the tests.
void fake_wifi_start(void);
bool fake_wifi_tick(int64_t now); // True while something is about to change
