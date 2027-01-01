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
};

// Open another app from key(). Back returns to the caller as it was left.
void app_go(const struct app *app);

extern const struct app stopwatch_app, settings_app, torch_app;
