#include "app.h"
#include "lang.h"
#include "timer.h"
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
    int tenths = (int)((elapsed + (running ? now - started : 0)) / 100), s = tenths / 10;
    int y = timer_digits(96, s / 3600, s / 60 % 60, s % 60);
    char text[8];
    snprintf(text, sizeof text, "%c%d s", *T(".|decimal point"), tenths % 10);
    ui_text(0, y + 12, UI_W, UI_CENTRE, UI_BODY, UI_MUTED, text);
    ui_keys("Back", running ? "Pause" : elapsed ? "Resume" : "Start", !running && elapsed ? "Reset" : NULL);
}

static int64_t next(int64_t now) { return running ? now + 100 : APP_IDLE; }

// Keeps time after Back, so it has neither open nor close.
const struct app stopwatch_app = { .name = N_("Stopwatch"), .key = key, .draw = draw, .next = next };
