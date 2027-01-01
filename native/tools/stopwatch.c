#include "app.h"
#include "ui.h"
#include <stdio.h>

static bool running;
static int64_t elapsed, started;

static enum app_action key(enum handset_key k, int64_t now)
{
    if (k == HS_OK) {
        if (running) elapsed += now - started;
        else started = now;
        running = !running;
        return APP_DRAW;
    }
    if (k == HS_RIGHT_SOFT && !running && elapsed) {
        elapsed = 0;
        return APP_DRAW;
    }
    return k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT ? APP_BACK : APP_IGNORED;
}

static void draw(int64_t now)
{
    unsigned tenths = (unsigned)(((elapsed + (running ? now - started : 0)) / 100) % 360000);
    char text[24];
    snprintf(text, sizeof text, "%02u:%02u", tenths/600 % 100, tenths/10 % 60);
    int y = ui_text(0, 96, UI_W, UI_CENTRE, UI_DIGITS, UI_INK, text);
    if (tenths >= 60000) snprintf(text, sizeof text, "+%u min  .%u s", tenths/60000 * 100, tenths % 10);
    else snprintf(text, sizeof text, ".%u s", tenths % 10);
    ui_text(0, y + 12, UI_W, UI_CENTRE, UI_BODY, UI_MUTED, text);
    ui_keys("Back", running ? "Pause" : elapsed ? "Resume" : "Start", !running && elapsed ? "Reset" : NULL);
}

static int64_t next(int64_t now) { return running ? now + 100 : APP_IDLE; }

// Keeps time after Back, so it has neither open nor close.
const struct app stopwatch_app = { .name = "Stopwatch", .key = key, .draw = draw, .next = next };
