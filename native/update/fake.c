// Plays the update service for the simulator and the tests.
#include "client.h"
#include "../os.h"
#include "fake.h"
#include <string.h>

static int64_t since;

static void ask(enum update_request request)
{
    if (request == UPDATE_AUTOMATIC_ON || request == UPDATE_AUTOMATIC_OFF) {
        os_update.automatic = request == UPDATE_AUTOMATIC_ON;
        return;
    }
    if (request == UPDATE_CHECK) os_update.state = UPDATE_CHECKING;
    if (request == UPDATE_INSTALL) os_update.state = UPDATE_DOWNLOADING;
    if (request == UPDATE_RESTART) os_power = OS_RESTART;
    os_update.progress = 0;
    since = os_now();
}

void fake_update_start(const char *version)
{
    os_update = (struct update_snapshot){ .known = true, .automatic = true };
    strncpy(os_update.current, version, sizeof os_update.current - 1);
    os_update_send = ask;
}

bool fake_update_tick(int64_t now)
{
    int64_t age = now - since;
    int step = (int)(age / 60);
    if (os_update.state == UPDATE_CHECKING) {
        if (age < 1200) return true;
        os_update.state = UPDATE_AVAILABLE;
        strcpy(os_update.available, "1.1.0");
    } else if (os_update.state == UPDATE_DOWNLOADING || os_update.state == UPDATE_INSTALLING) {
        os_update.progress = step < 100 ? step : 100;
        if (step < 100) return true;
        os_update.progress = 0;
        since = now;
        if (os_update.state++ == UPDATE_DOWNLOADING) return true;
    }
    return false;
}
