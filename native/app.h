// A native Tool in a file of its own. The shell owns the panel, the lid, calls
// and the End key, and opens one app at a time. Apps make no Linux or D-Bus
// calls, so the same file also builds for the PC and the simulator.
#pragma once

#include "keys.h"
#include <stdbool.h>
#include <stdint.h>

enum app_action {
    APP_IGNORED, // Nothing changed on screen.
    APP_DRAW,
    APP_BACK     // Leave, as the left softkey does at the app's first page.
};
#define APP_IDLE INT64_MAX

// Times are monotonic milliseconds. Only name, key and draw are required.
struct app {
    const char *name;
    void (*open)(int64_t now);  // From Tools or app_go, never on return to it.
    void (*close)(void);        // Left for good, including by End.
    enum app_action (*key)(enum handset_key key, int64_t now);
    void (*draw)(int64_t now);  // ui.h calls for the body and the softkeys.
    int64_t (*next)(int64_t now); // Next redraw without a key, or APP_IDLE.
    bool (*typing)(void);       // While true a held digit arrives as HS_HOLD_n.
    void (*show)(const char *arg); // Where to start, from app_show(). After open.
    bool (*bright)(int64_t now);   // While true the screen stays on, at full light.
};

// Open another app from key() or next(). Back returns to the caller as it was left.
void app_go(const struct app *app);
// Open a Tool by its id, just so, and hand it a place to start, such as a
// phone number or a file. Nothing happens if this build doesn't have it.
void app_show(const char *tool, const char *arg);

extern const struct app notices_app, settings_app, hue_app;
extern const struct app phone_app, messages_app, contacts_app, mail_app;
extern const struct app clock_app, alarms_app, timer_app, calendar_app, calculator_app;
extern const struct app files_app, spotify_app, tickets_app;
