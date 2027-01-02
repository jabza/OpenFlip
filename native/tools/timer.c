// The timer: counting down, the popup at the end, and the page to set it.
#include "timer.h"
#include "alarms.h"
#include "app.h"
#include "lang.h"
#include "notices.h"
#include "os.h"
#include "platform.h"
#include "text.h"
#include "ui.h"
#include "wake.h"
#include "when.h"
#include <stdio.h>
#include <string.h>

enum { VERSION = 1, RECENT = 4, MINUTE = 60000, RING = 5*MINUTE, DRIFT = 2000, DIGITS_Y = 110 };
#define FIRST { 300, 600, 900, 180 }
enum state { READY, RUNNING, PAUSED };

static struct saved {
    int version;
    int state;
    int recent[RECENT];  // Seconds, the last used first
    int64_t length, left; // ms, left while it is paused
    int64_t end;         // Wall clock, or 0 while the clock isn't set
} saved = { .recent = FIRST };
static int64_t end;      // The same moment in monotonic ms
static bool known;       // False from a restart until the clock is set
static bool ringing, heard;
static int64_t since;    // Monotonic, when the sound started

static void keep(int64_t now)
{
    int64_t wall = clock_now(now);
    saved.version = VERSION;
    saved.end = saved.state == RUNNING && wall ? wall + end - now : 0;
    store_save("timer", &saved, sizeof saved);
    wake_want(WAKE_TIMER, saved.end);
}

void timer_load(void)
{
    bool good = store_load("timer", &saved, sizeof saved) == (int)sizeof saved && saved.version == VERSION &&
                saved.state >= READY && saved.state <= PAUSED && saved.length >= 0 && saved.left >= 0;
    for (int i = 0; good && i < RECENT; ++i) good = saved.recent[i] > 0;
    if (!good) saved = (struct saved){ .recent = FIRST };
    if (saved.state == RUNNING && !saved.end) saved.state = READY; // Nothing tells how long the phone was off.
    known = ringing = false;
}

// The monotonic clock stops in standby and ends with a restart. The wall clock
// goes on, but somebody may set it back.
static void follow(int64_t now)
{
    int64_t wall = clock_now(now);
    if (!wall) return;
    if (!known) {
        end = now + saved.end - wall;
        known = true;
        wake_want(WAKE_TIMER, saved.end);
        return;
    }
    int64_t drift = wall + end - now - saved.end;
    if (saved.end && drift > DRIFT) end -= drift;
    else if (!saved.end || drift < -DRIFT) keep(now);
}

static void reset(int64_t now)
{
    saved.state = READY;
    saved.left = 0;
    keep(now);
}

static const struct app popup;

static void stop(int64_t now)
{
    ringing = false;
    alert_stop();
    reset(now);
}

static void length_text(char *out, int size) { when_length(out, size, (int)(saved.length / 1000)); }

static void unanswered(int64_t now)
{
    struct notice n = { .key = "timer", .tool = "clock", .when = saved.end };
    char length[16];
    length_text(length, sizeof length);
    COPY(n.title, T("Time is up"));
    snprintf(n.text, sizeof n.text, T("%s timer"), length);
    notice_post(&n);
    stop(now);
}

// Waits for a call, an alarm or a reminder, and sounds again after it.
static void ring(int64_t now)
{
    const struct phone *s = os_phone();
    if (s->call || (s->popup && s->popup != &popup)) {
        heard = false;
        return;
    }
    if (!s->popup) {
        os_popup(&popup);
        heard = false;
    }
    if (!heard) {
        heard = true;
        since = now;
        alert_play(ALERT_TIMER);
    }
    if (now - since < RING) return;
    unanswered(now);
    os_popup_done(&popup);
}

void timer_tick(int64_t now)
{
    if (saved.state != RUNNING) return;
    if (!ringing) {
        follow(now);
        if (!known || now < end) return;
        if (now - end >= RING) {
            unanswered(now);
            return;
        }
        ringing = true;
    }
    ring(now);
}

int64_t timer_next(int64_t now)
{
    const struct phone *s = os_phone();
    if (saved.state != RUNNING || !known) return APP_IDLE;
    if (!ringing) return end;
    if (s->call || (s->popup && s->popup != &popup)) return APP_IDLE;
    return s->popup ? since + RING : now;
}

static enum app_action popup_key(enum handset_key k, int64_t now)
{
    (void)k;
    stop(now);
    return APP_BACK;
}

static void popup_draw(int64_t now)
{
    (void)now;
    char length[16];
    length_text(length, sizeof length);
    ui_empty(UI_ICON_TIMER, "Time is up", length);
    if (!os_phone()->closed) ui_keys(NULL, "Stop", NULL);
}

static const struct app popup = { .name = N_("Timer"), .key = popup_key, .draw = popup_draw };

// --- the page ---
static int typed;        // As on a microwave: 130 is 1:30, and so is 90
static int pick;         // In saved.recent

static int chosen(void)
{
    return typed ? typed / 10000 * 3600 + typed / 100 % 100 * 60 + typed % 100 : saved.recent[pick];
}

// Moves it to the front of the last used ones.
static void use(int seconds)
{
    int at = 0;
    while (at < RECENT - 1 && saved.recent[at] != seconds) ++at;
    memmove(saved.recent + 1, saved.recent, (size_t)at * sizeof *saved.recent);
    saved.recent[0] = seconds;
    saved.length = saved.left = seconds * 1000LL;
    typed = pick = 0;
}

static void run(int64_t now)
{
    saved.state = RUNNING;
    end = now + saved.left;
    known = true;
    keep(now);
}

static int64_t remaining(int64_t now)
{
    int64_t ms = saved.state == PAUSED ? saved.left : end - now;
    return ms > 0 ? ms : 0;
}

static enum app_action ready_key(enum handset_key k, int64_t now)
{
    if (k >= HS_DIGIT_0 && k <= HS_DIGIT_9) {
        if (typed >= 10000 || (!typed && k == HS_DIGIT_0)) return APP_IGNORED;
        typed = typed*10 + k - HS_DIGIT_0;
    } else if (typed && (k == HS_BACK || k == HS_RIGHT_SOFT)) typed /= 10;
    else if (k == HS_UP || k == HS_DOWN) {
        if (!typed) pick = (pick + (k == HS_UP ? 1 : RECENT - 1)) % RECENT;
        typed = 0;
    } else if (k == HS_OK) {
        use(chosen());
        run(now);
    } else return k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT ? APP_BACK : APP_IGNORED;
    return APP_DRAW;
}

static enum app_action key(enum handset_key k, int64_t now)
{
    if (saved.state == READY) return ready_key(k, now);
    if (k == HS_BACK || k == HS_LEFT || (k == HS_LEFT_SOFT && (saved.state == PAUSED || remaining(now) <= MINUTE))) return APP_BACK;
    if (saved.state == PAUSED) {
        if (k == HS_OK) run(now);
        else if (k == HS_RIGHT_SOFT) reset(now);
        else return APP_IGNORED;
        return APP_DRAW;
    }
    if (k == HS_RIGHT_SOFT) {
        end += MINUTE;
        saved.length += MINUTE;
    } else if (k == HS_LEFT_SOFT) {
        end -= MINUTE;
        saved.length -= MINUTE;
    } else if (k == HS_OK) {
        saved.left = remaining(now);
        saved.state = PAUSED;
    } else return APP_IGNORED;
    keep(now);
    return APP_DRAW;
}

// A second counts until it is over, so that 0:00 is the end.
static int seconds_left(int64_t now) { return (int)((remaining(now) + 999) / 1000); }

static void state_text(char *out, int size)
{
    char at[12];
    when_time(at, sizeof at, saved.end);
    if (saved.state == PAUSED) snprintf(out, size, "%s", T("Paused"));
    else if (*at) snprintf(out, size, T("Rings at %s"), at);
    else *out = 0;
}

void timer_row(struct ui_row *out, int64_t now)
{
    static char left[16], state[40];
    *out = (struct ui_row){ .icon = UI_ICON_NONE, .text = T("Timer"), .mark = UI_MORE };
    if (saved.state == READY) return;
    when_length(left, sizeof left, seconds_left(now));
    state_text(state, sizeof state);
    out->tag = left;
    out->detail = *state ? state : NULL;
    out->strong = saved.state == RUNNING;
}

// Large minutes and seconds, with the hours small in front if there are any.
// Returns the y below.
static int digits(int y, int hours, int minutes, int seconds)
{
    char large[8], small[8] = "";
    snprintf(large, sizeof large, "%02d:%02d", minutes % 100, seconds % 100);
    if (hours) snprintf(small, sizeof small, "%dh", hours % 1000);
    int side = hours ? ui_width(UI_BOLD, small) + 6 : 0;
    int w = ui_width(UI_DIGITS, large), x = (UI_W - side - w) / 2;
    int below = ui_text(x + side, y, w + 1, UI_LEFT, UI_DIGITS, UI_INK, large);
    ui_text(x, below - ui_height(UI_BOLD) - 4, side, UI_LEFT, UI_BOLD, UI_ACCENT, small);
    return below;
}

// The times that Up and Down go to, above and below the chosen one.
static void neighbour(int y, int way)
{
    char text[16];
    int s = saved.recent[(pick + way + RECENT) % RECENT];
    when_length(text, sizeof text, s);
    if (s < 600) snprintf(text, sizeof text, "%02d:%02d", s / 60, s % 60); // As wide as the others
    ui_text(0, y, UI_W, UI_CENTRE, UI_BODY, UI_MUTED, text);
}

static void draw(int64_t now)
{
    if (saved.state == READY) {
        int s = chosen();
        if (typed) digits(DIGITS_Y, typed / 10000, typed / 100 % 100, typed % 100);
        else {
            int below = digits(DIGITS_Y, s / 3600, s / 60 % 60, s % 60);
            neighbour(DIGITS_Y - ui_height(UI_BODY) - 16, 1);
            neighbour(below + 16, -1);
        }
        ui_keys("Back", "Start", typed ? "Delete" : NULL);
        return;
    }
    int s = seconds_left(now);
    int y = digits(DIGITS_Y, s / 3600, s / 60 % 60, s % 60) + 18;
    ui_bar(2*UI_PAD, y, UI_W - 4*UI_PAD, 14, (int)(remaining(now) / 100), (int)(saved.length / 100));
    char text[40];
    state_text(text, sizeof text);
    ui_text(0, y + 26, UI_W, UI_CENTRE, UI_SMALL, UI_MUTED, text);
    if (saved.state == PAUSED) ui_keys("Back", "Resume", "Reset");
    else ui_keys(remaining(now) > MINUTE ? "-1 min" : "Back", "Pause", "+1 min");
}

// When the second on screen changes.
static int64_t next(int64_t now)
{
    if (saved.state != RUNNING) return APP_IDLE;
    int64_t ms = remaining(now);
    return ms ? now + (ms - 1) % 1000 + 1 : APP_IDLE;
}

static void open(int64_t now)
{
    (void)now;
    typed = pick = 0;
}

const struct app timer_app = { .name = N_("Timer"), .open = open, .key = key, .draw = draw, .next = next };
