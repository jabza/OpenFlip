// A radio that finds the same few networks. A password of zeros is wrong.
#include "networks.h"
#include "os.h"
#include "settings.h"
#include <string.h>

static const struct wifi_network around[] = {
    { "Home", 3, WIFI_PASSWORD, true, false }, { "Upstairs", 2, WIFI_PASSWORD, false, false },
    { "Library guest", 2, WIFI_OPEN, false, false }, { "University", 1, WIFI_LOGIN, false, false },
    { "The neighbours with a long name", 1, WIFI_PASSWORD, false, false }, { "Garage", 0, WIFI_PASSWORD, false, false },
};
enum { AROUND = sizeof around / sizeof *around };
static int64_t since;
static bool good;

static int place(const char *name)
{
    for (int i = 0; i < os_wifi.count; ++i) if (!strcmp(os_wifi.list[i].name, name)) return i;
    return -1;
}

static void connect(int i)
{
    for (int j = 0; j < os_wifi.count; ++j) os_wifi.list[j].connected = false;
    struct wifi_network n = os_wifi.list[i];
    memmove(os_wifi.list + 1, os_wifi.list, (size_t)i * sizeof n);
    n.connected = n.saved = true;
    os_wifi.list[0] = n;
}

static void ask(enum wifi_ask what, const char *name, const char *password)
{
    int i = name ? place(name) : -1;
    if (what == WIFI_SCAN) {
        os_wifi.searching = !os_wifi.count;
        since = os_now();
    } else if (what == WIFI_FORGET && i >= 0) os_wifi.list[i].saved = os_wifi.list[i].connected = false;
    else if (what == WIFI_JOIN) {
        strncpy(os_wifi.tried, name, sizeof os_wifi.tried - 1);
        os_wifi.joining = true;
        os_wifi.problem = WIFI_FINE;
        good = i >= 0 && !(password && !strcmp(password, "00000000"));
        since = os_now();
    }
}

void fake_wifi_start(void)
{
    memset(&os_wifi, 0, sizeof os_wifi);
    os_wifi.known = true;
    os_wifi.count = AROUND;
    memcpy(os_wifi.list, around, sizeof around);
    connect(0);
    os_wifi_ask = ask;
}

bool fake_wifi_tick(int64_t now)
{
    if (!setting(SET_wifi)) os_wifi.count = 0;
    bool waits = os_wifi.searching || os_wifi.joining;
    if (!waits || now - since < 1500) return waits;
    if (os_wifi.searching) {
        fake_wifi_start();
        return false;
    }
    os_wifi.joining = false;
    os_wifi.problem = good ? WIFI_FINE : place(os_wifi.tried) < 0 ? WIFI_FAILED : WIFI_WRONG_PASSWORD;
    if (good) connect(place(os_wifi.tried));
    return false;
}
