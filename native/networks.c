#include "networks.h"
#include "settings.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>

struct wifi_view os_wifi;
void (*os_wifi_ask)(enum wifi_ask ask, const char *name, const char *password);

enum { SCAN_MS = 15000, NOTE_MS = 3000 };
static enum page_of { LIST, NAME, PASSWORD, FORGET } page;
static struct ui_list list;
static struct ui_editor editor;
static char at[33], name[33], password[64];
static int64_t scan_at, note_until;
static const char *note;

static bool on(void) { return setting(SET_wifi) && os_wifi_ask; }
static int shown(void) { return on() ? os_wifi.count : 0; }
// The switch, the networks, and a way to type the name of a hidden one.
static int rows(void) { return on() ? shown() + 2 : 1; }
static const struct wifi_network *network(int row) { return row > 0 && row <= shown() ? &os_wifi.list[row-1] : NULL; }

static const struct wifi_network *find(const char *wanted)
{
    for (int i = 1; i <= shown(); ++i)
        if (!strcmp(network(i)->name, wanted)) return network(i);
    return NULL;
}

// Networks come and go while the owner looks. Stay on the same one.
static void follow(void)
{
    const struct wifi_network *n = *at ? find(at) : NULL;
    if (n) list.selected = (int)(n - os_wifi.list) + 1;
    list.count = rows();
    if (list.selected >= list.count) list.selected = list.count - 1;
}

static void stay(void)
{
    const struct wifi_network *n = network(list.selected);
    snprintf(at, sizeof at, "%s", n ? n->name : "");
}

const char *wifi_tag(void)
{
    if (!on()) return "Off";
    for (int i = 1; i <= shown(); ++i) if (network(i)->connected) return network(i)->name;
    return "On";
}

static void forget_password(void)
{
    volatile char *p = password;
    for (size_t i = 0; i < sizeof password; ++i) p[i] = 0;
}

static void type(enum page_of what)
{
    page = what;
    ui_editor_open(&editor, page == NAME ? name : password, page == NAME ? sizeof name : sizeof password);
    editor.mode = page == NAME ? UI_ABC_ONCE : UI_LOWER;
}

static void say(const char *what, int64_t now)
{
    note = what;
    note_until = now + NOTE_MS;
}

static void choose(int64_t now)
{
    const struct wifi_network *n = network(list.selected);
    if (!list.selected) {
        if (!os_wifi_ask) say("Not available yet", now);
        else setting_set(SET_wifi, !setting(SET_wifi));
        scan_at = now;
    } else if (!n) {
        *name = 0;
        type(NAME);
    } else if (n->connected || (os_wifi.joining && !strcmp(os_wifi.tried, n->name))) return;
    else if (n->lock == WIFI_LOGIN) say("It asks for a user name. OpenFlip can't do that yet.", now);
    else if (n->lock == WIFI_OPEN || (n->saved && !(os_wifi.problem && !strcmp(os_wifi.tried, n->name))))
        os_wifi_ask(WIFI_JOIN, n->name, NULL);
    else {
        // After a wrong password, correct it rather than type it all again.
        if (strcmp(name, n->name)) forget_password();
        snprintf(name, sizeof name, "%s", n->name);
        type(PASSWORD);
    }
}

static enum app_action edit(enum handset_key k, int64_t now)
{
    enum ui_edit did = ui_editor_key(&editor, k, now);
    size_t n = strlen(password);
    if (did == UI_EDIT_CANCEL) page = LIST;
    if (did == UI_EDIT_DONE && page == NAME) {
        if (!*name) editor.error = "Type the network's name";
        else { forget_password(); type(PASSWORD); }
    } else if (did == UI_EDIT_DONE) {
        // A hidden network may have none.
        if (n < 8 && (n || find(name))) editor.error = "At least 8 letters or digits";
        else {
            os_wifi_ask(WIFI_JOIN, name, n ? password : NULL);
            page = LIST;
        }
    }
    return did == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
}

static enum app_action key(enum handset_key k, int64_t now)
{
    bool back = k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT, said = note;
    note = NULL;
    if (page == NAME || page == PASSWORD) return edit(k, now);
    if (page == FORGET) {
        if (k == HS_OK) os_wifi_ask(WIFI_FORGET, at, NULL);
        if (k == HS_OK || back) page = LIST;
        return k == HS_OK || back ? APP_DRAW : APP_IGNORED;
    }
    follow();
    const struct wifi_network *n = network(list.selected);
    if (back) return APP_BACK;
    if (ui_list_key(&list, k)) stay();
    else if (k == HS_OK || k == HS_RIGHT) choose(now);
    else if (k == HS_RIGHT_SOFT && n && n->saved) page = FORGET;
    else return said ? APP_DRAW : APP_IGNORED;
    return APP_DRAW;
}

static void row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    const struct wifi_network *n = network(i);
    if (!i) {
        out->text = "Wi-Fi";
        out->mark = on() ? UI_ON : UI_OFF;
        out->dim = !os_wifi_ask;
    } else if (!n) {
        out->text = "Other network";
        out->tag = !shown() && os_wifi.searching ? "Searching" : NULL;
    } else {
        bool tried = !strcmp(os_wifi.tried, n->name);
        out->text = n->name;
        out->strong = n->connected;
        out->dim = n->lock == WIFI_LOGIN;
        if (n->connected) out->mark = UI_CHOSEN;
        else out->tag = tried && os_wifi.joining ? "Joining" :
                        tried && os_wifi.problem ? os_wifi.problem == WIFI_WRONG_PASSWORD ? "Wrong password" : "Failed" :
                        n->bars < 1 ? "Weak" : n->saved ? "Saved" : n->lock == WIFI_OPEN ? "Open" : NULL;
    }
}

static void draw(int64_t now)
{
    if (page == NAME || page == PASSWORD) {
        ui_title(page == NAME ? "Network name" : name);
        ui_editor_draw(&editor, UI_TOP + 12, 120);
        ui_editor_hint(&editor, UI_TOP + 140);
        ui_keys("Cancel", page == NAME ? "Next" : "Join", "Delete");
        return;
    }
    if (page == FORGET) {
        ui_confirm(UI_ICON_WIFI, "Forget this network?", at);
        ui_keys("Back", "Forget", NULL);
        return;
    }
    follow();
    ui_list_draw(&list, 1, row, NULL);
    const struct wifi_network *n = network(list.selected);
    ui_keys("Back", !list.selected ? on() ? "Turn off" : "Turn on" : !n ? "Type" : n->connected ? NULL : "Join",
            n && n->saved ? "Forget" : NULL);
    if (note && now < note_until) ui_note(note);
}

static int64_t next(int64_t now)
{
    int64_t due = APP_IDLE;
    if (on()) {
        if (now >= scan_at) {
            os_wifi_ask(WIFI_SCAN, NULL, NULL);
            scan_at = now + SCAN_MS;
        }
        due = scan_at;
    }
    if (note && now < note_until && note_until < due) due = note_until;
    if (page == NAME || page == PASSWORD) {
        if (ui_editor_tick(&editor, now)) return now;
        int64_t at_ms = ui_editor_due(&editor);
        if (at_ms && at_ms < due) due = at_ms;
    }
    return due;
}

static void open(int64_t now)
{
    page = LIST;
    list = (struct ui_list){0};
    *at = *name = 0;
    note = NULL;
    scan_at = now;
}
static bool typing(void) { return (page == NAME || page == PASSWORD) && ui_editor_holds(&editor); }

const struct app wifi_app = {
    .name = "Wi-Fi", .open = open, .close = forget_password, .key = key, .draw = draw, .next = next, .typing = typing
};
