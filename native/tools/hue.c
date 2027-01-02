// Philips Hue lights without their app. Open it and press OK: the light that
// was used last is still selected. A digit sets its brightness from the list.
#include "app.h"
#include "hardware.h"
#include "hue/hue.h"
#include "lang.h"
#include "text.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
enum { ALL = 0, NOTE_MS = 2500, STRIP_H = 46, COOL = 0, SOFT = 60, STEP = 10 };

// Each keeps clear of its neighbours, also on a light with fewer colours.
static const struct { const char *name; struct hue_colour at; } palette[] = {
    { N_("White"), {0, 0} }, { N_("Red"), {6800, 3100} }, { N_("Orange"), {5430, 4070} }, { N_("Yellow"), {4455, 4845} },
    { N_("Green"), {2100, 6800} }, { N_("Turquoise"), {1900, 3900} }, { N_("Sky blue"), {1890, 2000} }, { N_("Blue"), {1550, 600} },
    { N_("Purple"), {2100, 950} }, { N_("Pink"), {4150, 2290} },
};

static enum { LIST, LIGHT, OPTIONS, SEARCH, HELP, RENAME, FORGET } page;
static struct hue_light lights[HUE_LIGHTS];
static int count;
static int chosen;                  // A light's id, or ALL
static int adding;
static struct ui_list list, dials, options, search;
static char name[HUE_NAME];
static struct ui_editor editor;
static const char *note;
static int64_t note_until;

static void say(const char *what, int64_t now)
{
    note = what;
    note_until = now + NOTE_MS;
}

// --- the lights ---
// Two or more have a row for all of them in front.
static int extra(void) { return count > 1; }

static void collect(void)
{
    count = hue_lights(lights);
    list.count = count + extra();
    list.selected = 0;
    for (int i = 0; i < count; ++i) if (lights[i].id == chosen) list.selected = i + extra();
    if (!list.selected) chosen = count == 1 ? lights[0].id : ALL;
}

// All of them as one light. It can do what any of them can.
static struct hue_light together(void)
{
    struct hue_light all = { .id = ALL, .state = HUE_AWAY };
    COPY(all.name, T("All lights"));
    bool lit = false;
    for (int i = 0; i < count && all.state != HUE_CONNECTED; ++i)
        if (lights[i].state <= HUE_CONNECTED) all.state = lights[i].state;
    for (int i = 0; i < count; ++i) {
        const struct hue_light *l = &lights[i];
        if (l->state != all.state) continue;
        all.dims |= l->dims;
        all.on |= l->on;
        // Shows the first one that is on. They may differ.
        if (l->dims && (!all.brightness || (l->on && !lit))) {
            all.brightness = l->brightness;
            lit = l->on;
        }
        if (l->warms && !all.warms) all.warmth = l->warmth;
        if (l->colours && !all.colours) all.colour = l->colour;
        all.warms |= l->warms;
        all.colours |= l->colours;
    }
    return all;
}

static struct hue_light current(void)
{
    for (int i = 0; i < count; ++i) if (lights[i].id == chosen) return lights[i];
    return together();
}

static bool white(const struct hue_light *l) { return !l->colour.x && !l->colour.y; }

// The nearest one, since a light or another app may have a slightly different red.
static int colour_index(const struct hue_light *l)
{
    int best = 0, least = INT32_MAX;
    for (int i = 1; i < COUNT(palette) && !white(l); ++i) {
        int dx = palette[i].at.x - l->colour.x, dy = palette[i].at.y - l->colour.y, far = dx*dx + dy*dy;
        if (far < least) {
            least = far;
            best = i;
        }
    }
    return best;
}

static const char *warmth_name(int warmth)
{
    static const char *const names[] = { N_("Daylight"), N_("Cool"), N_("Neutral"), N_("Warm"), N_("Candle") };
    return T(names[(warmth + 12) / 25]);
}

// --- keys ---
// From one ten to the next. The lowest is 1, not off.
static int stepped(int value, int way, int lowest)
{
    value = way > 0 ? (value / STEP + 1) * STEP : (value - 1) / STEP * STEP;
    return value < lowest ? lowest : value > 100 ? 100 : value;
}

// A digit works on the list and on the light's own page.
static bool digit(const struct hue_light *l, enum handset_key k)
{
    if (k < HS_DIGIT_0 || k > HS_DIGIT_9 || l->state > HUE_CONNECTED) return false;
    hue_brightness(l->id, k == HS_DIGIT_0 ? 100 : (k - HS_DIGIT_0) * STEP);
    return true;
}

static void toggle(const struct hue_light *l, int64_t now)
{
    hue_toggle(l->id);
    if (l->state == HUE_CONNECTING) say("Switches as soon as it's connected.", now);
}

static void look(void)
{
    page = SEARCH;
    search = (struct ui_list){0};
    hue_scan(true);
}

static bool list_key(enum handset_key k, int64_t now)
{
    struct hue_light l = current();
    if (!count) {
        if (k == HS_OK) look();
        return k == HS_OK;
    }
    if (ui_list_key(&list, k)) chosen = list.selected < extra() ? ALL : lights[list.selected - extra()].id;
    else if (digit(&l, k)) return true;
    else if (k == HS_RIGHT_SOFT && l.id == ALL) look();
    else if (k == HS_RIGHT_SOFT) {
        page = OPTIONS;
        options = (struct ui_list){ .count = 3 };
    } else if (k == HS_OK && l.state == HUE_UNPAIRED) look();
    else if (k == HS_RIGHT || (k == HS_OK && l.state == HUE_AWAY)) {
        page = LIGHT;
        dials = (struct ui_list){0};
    } else if (k == HS_OK) toggle(&l, now);
    else return false;
    return true;
}

enum dial { BRIGHTNESS, WARMTH, COLOUR };
static int dials_of(const struct hue_light *l, enum dial out[3])
{
    int n = 0;
    if (l->dims) out[n++] = BRIGHTNESS;
    if (l->warms) out[n++] = WARMTH;
    if (l->colours) out[n++] = COLOUR;
    return n;
}

static void turn(const struct hue_light *l, enum dial dial, int way)
{
    if (dial == BRIGHTNESS) hue_brightness(l->id, stepped(l->brightness, way, 1));
    else if (dial == WARMTH) hue_warmth(l->id, white(l) ? stepped(l->warmth, way, COOL) : l->warmth);
    else {
        int i = (colour_index(l) + way + COUNT(palette)) % COUNT(palette);
        if (i) hue_colour(l->id, palette[i].at);
        else hue_warmth(l->id, SOFT);
    }
}

static bool light_key(enum handset_key k, int64_t now)
{
    struct hue_light l = current();
    enum dial all[3];
    if (l.state > HUE_CONNECTED) return false;
    dials.count = dials_of(&l, all);
    if (ui_list_key(&dials, k) || digit(&l, k)) return true;
    if (k == HS_OK) toggle(&l, now);
    else if ((k == HS_LEFT || k == HS_RIGHT) && l.state == HUE_CONNECTED && dials.count)
        turn(&l, all[dials.selected], k == HS_RIGHT ? 1 : -1);
    else return false;
    return true;
}

static bool options_key(enum handset_key k)
{
    if (ui_list_key(&options, k)) return true;
    if (k != HS_OK && k != HS_RIGHT) return false;
    if (options.selected == 0) look();
    else if (options.selected == 1) {
        struct hue_light l = current();
        COPY(name, l.name);
        ui_editor_open(&editor, name, sizeof name);
        page = RENAME;
    } else page = FORGET;
    return true;
}

static bool search_key(enum handset_key k)
{
    struct hue_light found[HUE_LIGHTS];
    search.count = hue_adding() == HUE_IDLE ? hue_found(found) : 0;
    if (hue_adding() == HUE_ADDING) return false;
    if (ui_list_key(&search, k)) return true;
    if (k == HS_RIGHT_SOFT) page = HELP;
    else if (k == HS_OK && search.count) {
        if (count == HUE_LIGHTS) return false;
        adding = found[search.selected].id;
        hue_add(adding);
    } else if (k == HS_OK && !hue_scanning()) look();
    else return false;
    return true;
}

static bool rename_key(enum handset_key k, int64_t now)
{
    enum ui_edit edit = ui_editor_key(&editor, k, now);
    if (edit == UI_EDIT_CANCEL) page = OPTIONS;
    if (edit == UI_EDIT_DONE && !*name) editor.error = N_("Give it a name");
    else if (edit == UI_EDIT_DONE) {
        hue_rename(chosen, name);
        page = LIST;
    }
    return edit != UI_EDIT_IGNORED;
}

static bool forget_key(enum handset_key k)
{
    if (k != HS_OK) return false;
    hue_forget(chosen);
    page = LIST;
    return true;
}

static bool up(void)
{
    if (page == LIST) return false;
    if (page == SEARCH) hue_scan(false);
    page = page == FORGET ? OPTIONS : page == HELP ? SEARCH : LIST;
    return true;
}

// What happened since the last key may have ended the page.
static void follow(void)
{
    if (page == SEARCH && hue_adding() == HUE_ADDED) {
        page = LIST;
        chosen = adding;
    }
    collect();
}

static enum app_action key(enum handset_key k, int64_t now)
{
    hue_open();
    follow();
    note = NULL;
    if (hue_bluetooth() == HUE_OFF && k == HS_OK) {
        radio_set(DEVICE_BT, true);
        return APP_DRAW;
    }
    bool off = hue_bluetooth() == HUE_OFF || hue_bluetooth() == HUE_ABSENT;
    if (page == RENAME && !off) return rename_key(k, now) ? APP_DRAW : APP_IGNORED;
    if (k == HS_BACK || k == HS_LEFT_SOFT || (k == HS_LEFT && page != LIGHT)) return !off && up() ? APP_DRAW : APP_BACK;
    if (off) return APP_IGNORED;
    bool changed = page == LIST ? list_key(k, now) : page == LIGHT ? light_key(k, now) : page == OPTIONS ? options_key(k) :
                   page == SEARCH ? search_key(k) : page == FORGET ? forget_key(k) : false;
    return changed ? APP_DRAW : APP_IGNORED;
}

// --- pictures ---
static const char *describe(const struct hue_light *l)
{
    static char text[48];
    if (l->state != HUE_CONNECTED) {
        static const char *const words[] = { N_("Connecting"), "", N_("Out of reach"), N_("Add it again") };
        return T(words[l->state]);
    }
    if (!l->on) return T("Off|light");
    if (!l->dims) return T("On|light");
    snprintf(text, sizeof text, white(l) ? "%d%%" : "%d%%, %s", l->brightness, T(palette[colour_index(l)].name));
    return text;
}

static const char *how_many(void)
{
    static char text[32];
    int here = 0, on = 0;
    for (int i = 0; i < count; ++i) {
        here += lights[i].state == HUE_CONNECTED;
        on += lights[i].state == HUE_CONNECTED && lights[i].on;
    }
    if (!on) return T("Off|light");
    snprintf(text, sizeof text, T("%d of %d on"), on, here);
    return text;
}

static void light_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static struct hue_light l;
    l = i < extra() ? together() : lights[i - extra()];
    bool here = l.state == HUE_CONNECTED;
    *out = (struct ui_row){ .icon = UI_ICON_BRIGHTNESS, .text = l.name, .dim = !here,
                            .detail = here && i < extra() ? how_many() : describe(&l),
                            .mark = !here ? UI_NO_MARK : l.on ? UI_ON : UI_OFF };
}

static const char *verb(const struct hue_light *l)
{
    return l->state == HUE_CONNECTING ? N_("Switch") : l->on ? N_("Turn off") : N_("Turn on");
}

static void list_draw(void)
{
    if (!count) {
        ui_empty(UI_ICON_BRIGHTNESS, "No lights yet", T("Philips Hue lights with Bluetooth work here without a bridge."));
        ui_keys("Back", "Add", NULL);
        return;
    }
    struct hue_light l = current();
    int y = UI_BOTTOM - STRIP_H;
    ui_list_draw_in(&list, 2, UI_TOP, y, light_row, NULL);
    if (l.state == HUE_CONNECTED && l.dims) {
        ui_fill(0, y, UI_W, 1, UI_LINE);
        ui_bar(UI_PAD, y + 9, UI_W - 2*UI_PAD, 10, l.on ? l.brightness : 0, 100);
        ui_text(UI_PAD, y + 24, UI_W - 2*UI_PAD, UI_CENTRE, UI_SMALL, UI_MUTED, T("1 to 9 dim, 0 is full"));
    }
    ui_keys("Back", l.state == HUE_AWAY ? "Help" : l.state == HUE_UNPAIRED ? "Add" : verb(&l), l.id == ALL ? "Add" : "More");
}

static void dial_row(int i, struct ui_row *out, void *ctx)
{
    static char percent[8];
    const struct hue_light *l = ctx;
    enum dial all[3];
    dials_of(l, all);
    *out = (struct ui_row){ .icon = UI_ICON_NONE };
    if (all[i] == BRIGHTNESS) {
        snprintf(percent, sizeof percent, "%d%%", l->brightness);
        *out = (struct ui_row){ .icon = UI_ICON_NONE, .text = T("Brightness"), .detail = l->on ? percent : T("Off|light"),
                                .level = l->on ? l->brightness : 0, .max = 100 };
    } else if (all[i] == WARMTH) {
        *out = (struct ui_row){ .icon = UI_ICON_NONE, .text = T("Warmth"), .detail = white(l) ? warmth_name(l->warmth) : T("Not in use"),
                                .level = l->warmth, .max = white(l) ? 100 : 0 };
    } else *out = (struct ui_row){ .icon = UI_ICON_NONE, .text = T("Colour"), .detail = T(palette[colour_index(l)].name) };
}

static void light_draw(void)
{
    struct hue_light l = current();
    enum dial all[3];
    ui_title(l.name);
    if (l.state > HUE_CONNECTED) {
        ui_empty(UI_ICON_BRIGHTNESS, describe(&l), l.state == HUE_AWAY ?
                 T("Check that it has power and is near. If it was reset, forget it and add it again.") :
                 T("This phone and the light no longer know each other."));
        ui_keys("Back", NULL, NULL);
        return;
    }
    dials.count = dials_of(&l, all);
    if (l.state == HUE_CONNECTING) ui_empty(UI_ICON_BRIGHTNESS, describe(&l), NULL);
    else if (!dials.count) ui_empty(UI_ICON_BRIGHTNESS, describe(&l), NULL);
    else {
        ui_list_draw(&dials, 2, dial_row, &l);
        int y = UI_BOTTOM - ui_height(UI_SMALL) - 10;
        ui_text(UI_PAD, y, UI_W - 2*UI_PAD, UI_CENTRE, UI_SMALL, UI_MUTED, T("Left and Right set it"));
    }
    ui_keys("Back", verb(&l), NULL);
}

static void option_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static const struct ui_row rows[] = {
        { .icon = UI_ICON_ADD, .text = N_("Add a light") }, { .icon = UI_ICON_EDIT, .text = N_("Rename") },
        { .icon = UI_ICON_DELETE, .text = N_("Forget") }
    };
    *out = rows[i];
    out->text = T(out->text);
}

static void found_row(int i, struct ui_row *out, void *ctx)
{
    *out = (struct ui_row){ .icon = UI_ICON_BRIGHTNESS, .text = ((const struct hue_light *)ctx)[i].name };
}

static void search_draw(void)
{
    struct hue_light found[HUE_LIGHTS];
    enum hue_adding state = hue_adding();
    ui_title(T("Add a light"));
    if (state == HUE_ADDING) {
        ui_empty(UI_ICON_BLUETOOTH, "Adding", T("Keep the phone close to the light."));
        ui_keys("Back", NULL, NULL);
        return;
    }
    if (state == HUE_REFUSED || state == HUE_FAILED) {
        bool no = state == HUE_REFUSED;
        ui_empty(UI_ICON_WARNING, no ? "The light refused" : "That didn't work",
                 no ? T("It may belong to another phone. Help says how to free it.") : T("Hold the phone close to the light and try again."));
        ui_keys("Back", "Try again", "Help");
        return;
    }
    search.count = hue_found(found);
    if (search.count) {
        ui_list_draw_in(&search, 1, UI_TOP, UI_BOTTOM - 30, found_row, found);
        ui_text(UI_PAD, UI_BOTTOM - 24, UI_W - 2*UI_PAD, UI_CENTRE, UI_SMALL, UI_MUTED,
                count == HUE_LIGHTS ? T("Ten lights is the most") : hue_scanning() ? T("Still looking") : T("That's all"));
    } else if (hue_scanning()) ui_empty(UI_ICON_BLUETOOTH, "Looking for lights", T("Switch the light on and hold the phone close to it."));
    else ui_empty(UI_ICON_BRIGHTNESS, "No lights found", T("One that is used by a phone or a bridge doesn't answer. Help says how to free it."));
    ui_keys("Back", search.count ? count < HUE_LIGHTS ? "Add" : NULL : hue_scanning() ? NULL : "Again", "Help");
}

static void help_draw(void)
{
    int w = UI_W - 2*UI_PAD;
    ui_title(T("Free a light"));
    int y = ui_para(UI_PAD, UI_TOP + 14, w, UI_LEFT, UI_SMALL, UI_INK,
                    T("In the Hue app: Settings, Voice assistants, Google Home, Make discoverable."));
    ui_para(UI_PAD, y + 12, w, UI_LEFT, UI_SMALL, UI_INK,
            T("Or reset it: hold both On and Off of a Hue dimmer switch near it for 10 seconds."));
    ui_keys("Back", NULL, NULL);
}

static void draw(int64_t now)
{
    follow();
    enum hue_bluetooth bluetooth = hue_bluetooth();
    if (bluetooth == HUE_OFF || bluetooth == HUE_ABSENT) {
        bool off = bluetooth == HUE_OFF;
        ui_empty(UI_ICON_BLUETOOTH, off ? "Bluetooth is off" : "No Bluetooth", off ? T("The phone reaches the lights with it.") :
                 T("It doesn't work on this phone yet."));
        ui_keys("Back", off ? "Turn on" : NULL, NULL);
        return;
    }
    switch (page) {
    case LIST: list_draw(); break;
    case LIGHT: light_draw(); break;
    case OPTIONS:
        ui_title(current().name);
        ui_list_draw(&options, 1, option_row, NULL);
        ui_keys("Back", "Choose", NULL);
        break;
    case SEARCH: search_draw(); break;
    case HELP: help_draw(); break;
    case RENAME:
        ui_title(T("Rename"));
        ui_editor_draw(&editor, UI_TOP + 12, 120);
        ui_editor_hint(&editor, UI_TOP + 140);
        ui_keys("Cancel", "Save", "Delete");
        break;
    case FORGET: {
        char question[HUE_NAME + 10];
        struct hue_light l = current();
        snprintf(question, sizeof question, T("Forget %s?"), l.name);
        ui_confirm(UI_ICON_DELETE, question, T("To add it again it has to be freed in the Hue app or reset."));
        ui_keys("Back", "Forget", NULL);
    } }
    if (note && now < note_until) ui_note(note);
}

static int64_t next(int64_t now)
{
    if (page == RENAME) {
        if (ui_editor_tick(&editor, now)) return now;
        int64_t due = ui_editor_due(&editor);
        return due ? due : APP_IDLE;
    }
    return note && now < note_until ? note_until : APP_IDLE;
}

static void open_hue(int64_t now)
{
    (void)now;
    page = LIST;
    note = NULL;
    hue_open();
}

static void close_hue(void) { hue_close(); }
static bool typing(void) { return page == RENAME && ui_editor_holds(&editor); }

const struct app hue_app = { .name = N_("Lights"), .open = open_hue, .close = close_hue, .key = key, .draw = draw,
                             .next = next, .typing = typing };
