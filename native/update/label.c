// What the update state is called on a screen. Without D-Bus, for the simulator.
#include "client.h"
#include <stdio.h>
#include <string.h>

void update_label(const struct update_snapshot *s, char text[23])
{
    static const struct { const char *problem, *text; } problems[] = {
        {"wifi", "Connect to Wi-Fi"}, {"power", "Charge the phone"}, {"space", "Storage is full"},
        {"download", "Download failed"}, {"bundle", "Update was rejected"},
    };
    for (unsigned i = 0; s->known && i < sizeof problems / sizeof *problems; ++i)
        if (!strcmp(s->problem, problems[i].problem)) {
            strcpy(text, problems[i].text);
            return;
        }
    if (!s->known) strcpy(text, "Not available");
    else switch (s->state) {
    case UPDATE_CHECKING: strcpy(text, "Checking"); break;
    case UPDATE_AVAILABLE: snprintf(text, 23, "Get %.18s", s->available); break;
    case UPDATE_DOWNLOADING: snprintf(text, 23, "Downloading %d%%", s->progress); break;
    case UPDATE_INSTALLING: snprintf(text, 23, "Installing %d%%", s->progress); break;
    case UPDATE_READY: strcpy(text, "Restart to update"); break;
    case UPDATE_TRIAL: strcpy(text, "Finishing update"); break;
    case UPDATE_ROLLED_BACK: snprintf(text, 23, "%.12s failed", s->available); break;
    default: strcpy(text, "Up to date"); break;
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
