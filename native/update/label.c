// What the update state is called on a screen. Without D-Bus, for the simulator.
#include "client.h"
#include "../lang.h"
#include <stdio.h>
#include <string.h>

void update_label(const struct update_snapshot *s, char text[UPDATE_LABEL])
{
    static const struct { const char *problem, *text; } problems[] = {
        {"wifi", N_("Connect to Wi-Fi")}, {"power", N_("Charge the phone")}, {"space", N_("Storage is full")},
        {"download", N_("Download failed")}, {"bundle", N_("Update was rejected")},
    };
    for (unsigned i = 0; s->known && i < sizeof problems / sizeof *problems; ++i)
        if (!strcmp(s->problem, problems[i].problem)) {
            strcpy(text, T(problems[i].text));
            return;
        }
    if (!s->known) strcpy(text, T("Not available"));
    else switch (s->state) {
    case UPDATE_CHECKING: strcpy(text, T("Checking")); break;
    case UPDATE_AVAILABLE: snprintf(text, UPDATE_LABEL, T("Get %.18s"), s->available); break;
    case UPDATE_DOWNLOADING: snprintf(text, UPDATE_LABEL, T("Downloading %d%%"), s->progress); break;
    case UPDATE_INSTALLING: snprintf(text, UPDATE_LABEL, T("Installing %d%%"), s->progress); break;
    case UPDATE_READY: strcpy(text, T("Restart to update")); break;
    case UPDATE_TRIAL: strcpy(text, T("Finishing update")); break;
    case UPDATE_ROLLED_BACK: snprintf(text, UPDATE_LABEL, T("%.12s failed"), s->available); break;
    default: strcpy(text, T("Up to date")); break;
    }
}

enum update_request update_action(const struct update_snapshot *s)
{
    if (!s->known) return UPDATE_REFRESH;
    switch (s->state) {
    case UPDATE_IDLE: case UPDATE_ROLLED_BACK: return UPDATE_CHECK;
    case UPDATE_AVAILABLE: return UPDATE_INSTALL;
    case UPDATE_READY: return UPDATE_RESTART;
    default: return UPDATE_REFRESH;
    }
}
