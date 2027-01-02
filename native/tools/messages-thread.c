// One conversation as a chat. A line at the left is theirs, at the right mine.
// Only what is in view is read and drawn, outwards from the chosen message.
#include "lang.h"
#include "messages.h"
#include "platform.h"
#include "text.h"
#include "ui.h"
#include "when.h"
#include <stdio.h>
#include <string.h>

enum {
    HIGH = UI_TOP + 6, LOW = UI_BOTTOM - 6,  // Between these a message counts as in view
    LEFT = 18, RIGHT = 214, ROOM = 186, GAP = 12,
    LINE = 160,                              // Bytes in one drawn line
    KEPT = 8, APART = 60*60000, LOOK_BACK = 20, SCROLL_LINES = 4
};

static char who[PHONE_NUMBER];
static int count;
static int64_t chosen, newest;
static int back, top;             // Of the chosen message. 0 is the newest.
static int first, last;           // The oldest and the newest one in view
static int view_top;              // Where the oldest begins
static bool at_end;               // The end of the newest one shows, so follow it

// --- reading ---

static struct { int back, height; struct sms sms; } kept[KEPT];

static void forget(void) { for (int i = 0; i < KEPT; ++i) kept[i].back = -1; }

// Good until KEPT others were read.
static const struct sms *message(int i)
{
    struct sms *m = &kept[i % KEPT].sms;
    if (kept[i % KEPT].back == i) return m;
    if (!phone_sms(who, i, m)) *m = (struct sms){0};
    readable(m->text);
    kept[i % KEPT].back = i;
    kept[i % KEPT].height = 0;
    return m;
}

static const char *words(int i)
{
    const char *text = message(i)->text;
    return *text ? text : T("Picture message, can't be shown");
}

static bool mine(int i) { return message(i)->state != SMS_RECEIVED; }

// A new day or a long pause starts with the time.
static bool dated(int i)
{
    int64_t when = message(i)->when;
    if (when <= 0) return false;
    if (i + 1 == count) return true;
    int64_t before = message(i + 1)->when;
    return when - before > APART || when_days(before, when);
}

// Only my newest message says how far it got, and each one that failed.
static const char *sign(int i)
{
    static const char *const signs[] = {
        [SMS_SENDING] = N_("Sending"), [SMS_SENT] = N_("Sent"), [SMS_DELIVERED] = N_("Delivered"), [SMS_FAILED] = N_("Not sent")
    };
    enum sms_state state = message(i)->state;
    if (state == SMS_RECEIVED || state == SMS_FAILED) return T(signs[state]);
    for (int newer = i - 1; newer >= 0; --newer) if (mine(newer) || i - newer > LOOK_BACK) return NULL;
    return T(signs[state]);
}

// --- lines ---

static int line_step(void) { return ui_height(UI_BODY) + 2; }
static int heading_step(void) { return ui_height(UI_SMALL) + 6; }
static int sign_step(void) { return ui_height(UI_SMALL) + 2; }

// Takes one line off the text. It ends at a space, or inside a word that is
// longer than a line. False after the last one.
static bool take_line(const char **text, char line[LINE])
{
    const char *s = *text;
    int n = 0, space = 0, width = 0;
    if (!*s) return false;
    while (s[n] && s[n] != '\n') {
        char c[5] = { s[n] };
        int size = 1;
        while (size < 4 && (s[n + size] & 0xc0) == 0x80) { c[size] = s[n + size]; ++size; }
        width += ui_width(UI_BODY, c);
        if ((width > ROOM && *c != ' ') || n + size >= LINE) {
            if (space) n = space;
            break;
        }
        n += size;
        if (*c == ' ') space = n;
    }
    *text += n + (s[n] == '\n');
    while (n && s[n - 1] == ' ') --n;
    memcpy(line, s, (size_t)n);
    line[n] = 0;
    return true;
}

static int height(int i)
{
    message(i);
    if (kept[i % KEPT].height) return kept[i % KEPT].height;
    char line[LINE];
    int h = (dated(i) ? heading_step() : 0) + (sign(i) ? sign_step() : 0);
    for (const char *text = words(i); take_line(&text, line);) h += line_step();
    message(i); // The sign may have looked far back.
    return kept[i % KEPT].height = h;
}

// --- what is in view ---

// Others may have come or gone since the last time.
static void follow(void)
{
    int64_t latest = message(0)->id;
    bool opened = !chosen, arrived = at_end && chosen == newest && latest > newest;
    newest = latest;
    if (back >= count) back = count - 1;
    if (opened || arrived) back = 0;
    else {
        while (back + 1 < count && message(back)->id > chosen) ++back;
        while (back && message(back - 1)->id <= chosen) --back;
    }
    chosen = message(back)->id;
    int room = LOW - height(back);
    if (opened && at_end) top = room;
    else if (opened || arrived || top > LOW - line_step() || top + height(back) < HIGH + line_step())
        top = room > HIGH ? room : HIGH;
}

static void arrange(void)
{
    forget();
    count = phone_sms_count(who);
    if (!count) return;
    follow();
    int bottom = top + height(back);
    first = last = back;
    while (bottom < LOW && last) bottom += GAP + height(--last);
    // No gap below the newest one, and none above the oldest.
    if (bottom < LOW) {
        top += LOW - bottom;
        bottom = LOW;
    }
    view_top = top;
    while (view_top > HIGH && first + 1 < count) view_top -= GAP + height(++first);
    if (view_top > HIGH) {
        top -= view_top - HIGH;
        bottom -= view_top - HIGH;
        view_top = HIGH;
        while (bottom < LOW && last) bottom += GAP + height(--last);
    }
    at_end = !last && bottom <= LOW;
}

void thread_open(const char *number, bool end)
{
    COPY(who, number);
    chosen = newest = 0;
    at_end = end;
}

bool thread_chosen(struct sms *out)
{
    arrange();
    if (count) *out = *message(back);
    return count;
}

// Scrolls through a message that is taller than the page before it goes on to
// the next. Never by more than a few lines, so that the eye can follow.
bool thread_scroll(enum handset_key key)
{
    bool up = key == HS_UP;
    if (!up && key != HS_DOWN) return false;
    arrange();
    if (!count) return false;
    int hidden = up ? HIGH - top : top + height(back) - LOW;
    if (hidden <= 0) {
        if (up ? back + 1 == count : !back) return false;
        if (up) {
            top -= GAP + height(++back);
            hidden = HIGH - top;
        } else {
            top += GAP + height(back--);
            hidden = top + height(back) - LOW;
        }
        chosen = message(back)->id;
    }
    if (hidden > SCROLL_LINES * line_step()) hidden = SCROLL_LINES * line_step();
    if (hidden > 0) top += up ? hidden : -hidden;
    return true;
}

// --- drawing ---

// Whole lines only, so that none is cut at the edge of the page. True if it's in view.
static bool put(int x, int y, int w, enum ui_align align, enum ui_font font, enum ui_tone tone, const char *text)
{
    if (y < UI_TOP || y + ui_height(font) > UI_BOTTOM) return false;
    ui_text(x, y, w, align, font, tone, text);
    return true;
}

static void paint(int i, int y, int64_t today)
{
    char line[LINE];
    const char *text, *how = sign(i);
    if (dated(i)) {
        char day[24], time[12];
        when_day(day, sizeof day, message(i)->when, today);
        when_time(time, sizeof time, message(i)->when);
        snprintf(line, sizeof line, "%s %s", day, time);
        put(0, y, UI_W, UI_CENTRE, UI_SMALL, UI_MUTED, line);
        y += heading_step();
    }
    int from = y > UI_TOP ? y : UI_TOP, widest = 0;
    for (text = words(i); mine(i) && take_line(&text, line);)
        if (ui_width(UI_BODY, line) > widest) widest = ui_width(UI_BODY, line);
    int x = mine(i) ? RIGHT - widest : LEFT;
    enum ui_tone tone = *message(i)->text ? UI_INK : UI_MUTED;
    bool any = false;
    for (text = words(i); y < UI_BOTTOM && take_line(&text, line); y += line_step())
        any |= put(x, y, UI_W - x, UI_LEFT, UI_BODY, tone, line);
    if (how) {
        any |= put(0, y, RIGHT, UI_RIGHT, UI_SMALL, message(i)->state == SMS_FAILED ? UI_ALERT : UI_MUTED, how);
        y += sign_step();
    }
    if (!any) return;
    int to = y < UI_BOTTOM ? y : UI_BOTTOM, thick = i == back ? 4 : 2;
    ui_fill(mine(i) ? RIGHT + 6 : LEFT - 6 - thick, from, thick, to - from, i == back ? UI_ACCENT : UI_LINE);
}

// How far along, counted in messages. Measuring all of them would take too long.
static void draw_bar(int bottom)
{
    int page = UI_BOTTOM - UI_TOP, unit = 100;
    int from = (count - 1 - first)*unit, to = (count - last)*unit;
    if (view_top < HIGH) from += (HIGH - view_top)*unit / height(first);
    if (bottom > LOW) to -= (bottom - LOW)*unit / height(last);
    if (!from && to == count*unit) return;
    int size = page*(to - from) / (count*unit);
    if (size < 8) size = 8;
    ui_fill(UI_W - 4, UI_TOP, 1, page, UI_LINE);
    ui_fill(UI_W - 5, UI_TOP + (page - size)*from / (count*unit - to + from), 3, size, UI_ACCENT);
}

bool thread_draw(int64_t now)
{
    arrange();
    if (!count) return false;
    int y = view_top, start = y;
    for (int i = first; i >= last; --i) {
        start = y;
        paint(i, y, wall_clock(now));
        y += height(i) + GAP;
    }
    draw_bar(y - GAP);
    return !last && start < LOW - line_step();
}
