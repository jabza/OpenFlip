#include "app.h"
#include "ui.h"
#include <stdio.h>

static bool running;
static int64_t elapsed, started;

static enum app_action key(enum handset_key k, int64_t now)
{
    if (k == HS_OK || k == HS_RIGHT_SOFT) {
        if (running) elapsed += now - started;
        else started = now;
        running = !running;
        return APP_DRAW;
    }
    if (k == HS_HASH && !running && elapsed) {
        elapsed = 0;
        return APP_DRAW;
    }
    return k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT ? APP_BACK : APP_IGNORED;
}

static void draw(int64_t now)
{
    unsigned tenths = (unsigned)(((elapsed + (running ? now - started : 0)) / 100) % 60000);
    char text[16];
    center(50, "STOPWATCH", &vt323_22, colors->accent);
    snprintf(text, sizeof text, "%02u:%02u", tenths/600 % 100, tenths/10 % 60);
    center(110, text, &vt323_64, colors->ink);
    snprintf(text, sizeof text, ".%u s", tenths % 10);
    center(180, text, &vt323_18, colors->accent);
    if (!running && elapsed) center(215, "# Reset", &vt323_18, colors->ink);
    ui_keys(minimal ? "Back" : "BACK", NULL, running ? "PAUSE" : elapsed ? "RESUME" : "START");
}

static int64_t next(int64_t now) { return running ? now + 100 : APP_IDLE; }

// Keeps time after Back, so it has neither open nor close.
const struct app stopwatch_app = { .name = "Stopwatch", .key = key, .draw = draw, .next = next };
