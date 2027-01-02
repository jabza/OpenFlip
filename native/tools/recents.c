// Recents: the calls of the past, newest first, and a page for each.
#include "app.h"
#include "calls.h"
#include "contacts.h"
#include "lang.h"
#include "phone/phone.h"
#include "platform.h"
#include "settings.h"
#include "ui.h"
#include "when.h"
#include <string.h>

enum { WINDOW = 8 };
static struct call_record window[WINDOW];
static int window_from, window_size;
static struct ui_list list;
static struct call_record chosen; // Stays chosen while newer calls arrive above it
static enum { LIST, CALL_PAGE, REMOVE, CLEAR } page;

static const struct kind { enum ui_icon icon; const char *name; } kinds[] = {
    [RECORD_OUT] = { UI_ICON_CALL_OUT, N_("Outgoing") }, [RECORD_IN] = { UI_ICON_CALL_IN, N_("Incoming") },
    [RECORD_MISSED] = { UI_ICON_CALL_MISSED, N_("Missed") }, [RECORD_DECLINED] = { UI_ICON_CLOSE, N_("Declined") }
};

static const struct call_record *at(int i)
{
    static const struct call_record none;
    if (i < window_from || i >= window_from + window_size) {
        window_from = i - i % WINDOW;
        window_size = phone_records(window_from, window, WINDOW);
    }
    return i < window_from + window_size ? &window[i - window_from] : &none;
}

static void choose(int i)
{
    list.selected = i;
    chosen = *at(i);
}

// For each key and draw. Only a few calls are in memory at a time.
static void look(void)
{
    window_size = 0;
    list.count = phone_record_count();
    if (!list.count) page = LIST;
    if (list.selected >= list.count) list.selected = list.count ? list.count - 1 : 0;
    if (!list.count || at(list.selected)->id == chosen.id) return;
    for (int i = 0; i < list.count; ++i) if (at(i)->id == chosen.id) { choose(i); return; }
    page = LIST; // It's gone. The next one took its row.
    choose(list.selected);
}

static const char *who(const struct call_record *c)
{
    return *c->name ? c->name : *c->number ? c->number : T("Private number");
}

static void open(int64_t now)
{
    (void)now;
    page = LIST;
    list = (struct ui_list){0};
    window_size = 0;
    choose(0);
    phone_records_seen(0);
}

static void show(const char *number)
{
    page = LIST;
    look();
    for (int i = 0; i < list.count; ++i)
        if (phone_same_number(at(i)->number, number)) { choose(i); return; }
}

// --- One call ----------------------------------------------------------------

enum { CALL, MESSAGE, PERSON, DELETE, ACTIONS };
static int actions[ACTIONS];  // A withheld number can only be deleted
static struct ui_list menu;

static void collect(void)
{
    menu.count = 0;
    for (int i = *chosen.number ? CALL : DELETE; i < ACTIONS; ++i) actions[menu.count++] = i;
}

static enum app_action call_key(enum handset_key k, int64_t now)
{
    collect();
    if (ui_list_key(&menu, k)) return APP_DRAW;
    // Not with Right: pressing it twice in the list would make a call.
    int action = k == HS_CALL ? CALL : k == HS_OK ? actions[menu.selected] : -1;
    if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) page = LIST;
    else if (action == CALL) calls_dial(chosen.number, now);
    else if (action == MESSAGE) app_show("messages", chosen.number);
    else if (action == PERSON) contacts_add(chosen.number);
    else if (action == DELETE) page = REMOVE;
    else return APP_IGNORED;
    return APP_DRAW;
}

static void action_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    bool known = *chosen.name;
    const struct ui_row rows[] = {
        [CALL] = { .icon = UI_ICON_PHONE, .text = T("Call") }, [MESSAGE] = { .icon = UI_ICON_MESSAGES, .text = T("Message") },
        [PERSON] = { .icon = known ? UI_ICON_PERSON : UI_ICON_ADD, .text = known ? T("Contact") : T("Add to contacts") },
        [DELETE] = { .icon = UI_ICON_DELETE, .text = T("Delete") }
    };
    *out = rows[actions[i]];
}

static void call_draw(int64_t now)
{
    static const char *const keys[] = {
        [CALL] = N_("Call"), [MESSAGE] = N_("Write"), [PERSON] = N_("Open"), [DELETE] = N_("Delete")
    };
    char day[48], text[12], length[12] = "";
    int step = setting(SET_large_text) ? 43 : 37, w = UI_W - 2*UI_PAD;
    chosen = *at(list.selected); // The name may be new
    collect();
    when_day(day, sizeof day, chosen.when, wall_clock(now));
    when_time(text, sizeof text, chosen.when);
    strcat(strcat(day, " "), text);
    if (chosen.seconds) when_length(length, sizeof length, chosen.seconds);
    ui_title(T(kinds[chosen.kind].name));
    int y = ui_text(UI_PAD, UI_TOP + 8, w, UI_LEFT, UI_BOLD, UI_INK, who(&chosen));
    if (*chosen.name) y = ui_text(UI_PAD, y + 2, w, UI_LEFT, UI_SMALL, UI_MUTED, chosen.number);
    ui_text(UI_PAD, y + 4, w, UI_LEFT, UI_SMALL, UI_MUTED, day);
    ui_text(UI_PAD, y + 4, w, UI_RIGHT, UI_SMALL, UI_MUTED, length);
    ui_list_draw_in(&menu, 1, UI_BOTTOM - ACTIONS*step, UI_BOTTOM, action_row, NULL);
    ui_keys("Back", keys[actions[menu.selected]], NULL);
}

// --- The list ----------------------------------------------------------------

static enum app_action list_key(enum handset_key k, int64_t now)
{
    if (k == HS_BACK || k == HS_LEFT || (k == HS_LEFT_SOFT && !list.count)) return APP_BACK;
    if (!list.count) return APP_IGNORED;
    if (ui_list_key(&list, k)) choose(list.selected);
    else if (k == HS_CALL) calls_dial(chosen.number, now);
    else if (k == HS_LEFT_SOFT && *chosen.number) app_show("messages", chosen.number);
    else if (k == HS_RIGHT_SOFT) page = CLEAR;
    else if (k == HS_OK || k == HS_RIGHT) {
        menu = (struct ui_list){0};
        page = CALL_PAGE;
    } else return APP_IGNORED;
    return APP_DRAW;
}

static void call_row(int i, struct ui_row *out, void *ctx)
{
    static char when[20];
    const struct call_record *c = at(i);
    when_short(when, sizeof when, c->when, *(const int64_t *)ctx);
    *out = (struct ui_row){ .icon = kinds[c->kind].icon, .text = who(c), .detail = when, .strong = c->kind == RECORD_MISSED };
}

static void list_draw(int64_t now)
{
    int64_t today = wall_clock(now);
    if (list.count) ui_list_draw(&list, 2, call_row, &today);
    else ui_empty(UI_ICON_RECENTS, "No calls yet", NULL);
    ui_keys(!list.count ? "Back" : *at(list.selected)->number ? "Message" : NULL, list.count ? "Open" : NULL, list.count ? "Clear" : NULL);
}

// --- The Tool ----------------------------------------------------------------

static enum app_action confirm_key(enum handset_key k)
{
    bool all = page == CLEAR;
    if (k == HS_OK) phone_record_delete(all ? 0 : chosen.id);
    else if (k != HS_BACK && k != HS_LEFT && k != HS_LEFT_SOFT) return APP_IGNORED;
    page = k == HS_OK || all ? LIST : CALL_PAGE;
    return APP_DRAW;
}

static enum app_action key(enum handset_key k, int64_t now)
{
    look();
    return page == LIST ? list_key(k, now) : page == CALL_PAGE ? call_key(k, now) : confirm_key(k);
}

static void draw(int64_t now)
{
    look();
    if (page == LIST) list_draw(now);
    else if (page == CALL_PAGE) call_draw(now);
    else {
        if (page == CLEAR) ui_confirm(UI_ICON_DELETE, "Clear all calls?", T("This can't be undone. Contacts and messages stay."));
        else ui_confirm(UI_ICON_DELETE, "Delete this call?", T("This can't be undone."));
        ui_keys("Back", page == CLEAR ? "Clear" : "Delete", NULL);
    }
}

const struct app recents_app = { .name = N_("Recents"), .open = open, .key = key, .draw = draw, .show = show };
