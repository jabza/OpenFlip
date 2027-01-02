#include "time-entry.h"
#include "settings.h"
#include "ui.h"
#include <stdio.h>

static void set_hour(struct time_entry *e, int hour)
{
    e->pm = hour >= 12;
    e->hour = e->half ? (hour + 11) % 12 + 1 : hour;
}

void time_entry_open(struct time_entry *e, int hour, int minute, int more)
{
    *e = (struct time_entry){ .minute = minute, .half = setting(SET_clock_12h) };
    e->own = e->half ? 3 : 2;
    e->all = e->own + more;
    set_hour(e, hour);
}

int time_entry_hour(const struct time_entry *e) { return e->half ? e->hour % 12 + 12*e->pm : e->hour; }

// The second digit completes a field. So does a first one that can't be
// followed, such as 7 for the hour. After 2, a 5 belongs to the minutes.
static void type(struct time_entry *e, int digit)
{
    int *value = e->field ? &e->minute : &e->hour;
    int high = e->field ? 59 : e->half ? 12 : 23;
    if (e->typed && *value*10 + digit > high) {
        e->typed = false;
        e->field = 1;
        type(e, digit);
        return;
    }
    *value = e->typed ? *value*10 + digit : digit;
    e->typed = !e->typed && digit*10 <= high;
    if (e->typed) return;
    if (!e->field && e->half && !e->hour) e->hour = 12;
    e->field = (e->field + 1) % e->all;
}

bool time_entry_key(struct time_entry *e, enum handset_key k)
{
    int step = k == HS_UP ? 1 : k == HS_DOWN ? -1 : 0;
    if (k == HS_LEFT || k == HS_RIGHT) e->field = (e->field + (k == HS_RIGHT ? 1 : e->all - 1)) % e->all;
    else if (e->field >= e->own) return false;
    else if (step && e->field == 1) e->minute = (e->minute + 60 + step) % 60;
    else if (step) set_hour(e, (time_entry_hour(e) + 24 + (e->field ? 12 : step)) % 24);
    else if (k >= HS_DIGIT_0 && k <= HS_DIGIT_9 && e->field < 2) {
        type(e, k - HS_DIGIT_0);
        return true;
    } else return false;
    e->typed = false;
    return true;
}

int time_entry_draw(const struct time_entry *e, int y)
{
    int pair = ui_width(UI_DIGITS, "00") + 4, colon = ui_width(UI_DIGITS, ":"), side = e->half ? ui_width(UI_BOLD, "pm") + 8 : 0;
    int high = ui_height(UI_DIGITS), small = ui_height(UI_BOLD) + 8;
    int x[] = { (UI_W - 2*pair - colon - side)/2, 0, 0 }, width[] = { pair, pair, side };
    x[1] = x[0] + pair + colon;
    x[2] = x[1] + pair;
    char part[3][4];
    snprintf(part[0], sizeof *part, "%02d", e->hour % 100);
    snprintf(part[1], sizeof *part, "%02d", e->minute % 100);
    snprintf(part[2], sizeof *part, "%s", e->pm ? "pm" : "am");
    for (int i = 0; i < e->own; ++i) {
        bool on = i == e->field;
        int top = i < 2 ? y : y + high - small;
        if (on) ui_select(x[i], top, width[i], i < 2 ? high : small);
        ui_text(x[i], i < 2 ? top : top + 4, width[i], UI_CENTRE, i < 2 ? UI_DIGITS : UI_BOLD, on ? UI_ON_SELECT : UI_INK, part[i]);
    }
    ui_text(x[0] + pair, y, colon + 1, UI_LEFT, UI_DIGITS, UI_INK, ":");
    return y + high;
}
