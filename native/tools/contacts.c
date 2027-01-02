// Contacts: the list, one person, and the page to change or add one. Other
// Tools borrow the list to choose a number.
#include "contacts.h"
#include "app.h"
#include "calls.h"
#include "lang.h"
#include "phone/phone.h"
#include "settings.h"
#include "text.h"
#include "ui.h"
#include "talk/talk.h"
#include <stdio.h>
#include <string.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
enum { WINDOW = 8, FILTER_H = 34, FIELD_H = 36 };

// --- The list ----------------------------------------------------------------

struct finder { char filter[16]; struct ui_list list; };
static struct finder people, chooser; // The Tool's own, and the one that others borrow
static struct contact window[WINDOW];
static int window_from, window_size;

// Only a few people are in memory at a time. Start afresh for each key and draw.
static void look(struct finder *f)
{
    window_size = 0;
    f->list.count = phone_contact_count(f->filter);
    if (f->list.selected >= f->list.count) f->list.selected = f->list.count ? f->list.count - 1 : 0;
}

static const struct contact *at(const struct finder *f, int i)
{
    static const struct contact nobody;
    if (i < window_from || i >= window_from + window_size) {
        window_from = i - i % WINDOW;
        window_size = phone_contacts(f->filter, window_from, window, WINDOW);
    }
    return i < window_from + window_size ? &window[i - window_from] : &nobody;
}

static enum app_action finder_key(struct finder *f, enum handset_key k)
{
    size_t n = strlen(f->filter);
    if (k >= HS_DIGIT_0 && k <= HS_DIGIT_9 && n < sizeof f->filter - 1) {
        f->filter[n] = (char)('0' + k - HS_DIGIT_0);
        f->filter[n + 1] = 0;
    } else if (k == HS_BACK && n) f->filter[n - 1] = 0;
    else if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) return APP_BACK;
    else return ui_list_key(&f->list, k) ? APP_DRAW : APP_IGNORED;
    f->list.selected = 0;
    return APP_DRAW;
}

static void person_row(int i, struct ui_row *out, void *ctx)
{
    out->text = at(ctx, i)->name;
}

static void finder_draw(struct finder *f, const char *left, const char *open, const char *more)
{
    look(f);
    int top = UI_TOP;
    if (*f->filter) {
        char typed[PHONE_NAME]; // In the letters of the name that it fits
        COPY(typed, f->filter);
        if (f->list.count) phone_matched(f->filter, at(f, f->list.selected)->name, typed);
        ui_icon(UI_PAD, top + (FILTER_H - 24)/2, UI_M, UI_ICON_SEARCH, UI_ACCENT);
        ui_text(UI_PAD + 34, top + (FILTER_H - ui_height(UI_BOLD))/2, UI_W - 2*UI_PAD - 34, UI_LEFT, UI_BOLD, UI_ACCENT, typed);
        top += FILTER_H;
        ui_fill(0, top - 1, UI_W, 1, UI_LINE);
    }
    if (f->list.count) ui_list_draw_in(&f->list, 1, top, UI_BOTTOM, person_row, f);
    else if (*f->filter) ui_empty(UI_ICON_SEARCH, "Nobody found", NULL);
    else ui_empty(UI_ICON_CONTACTS, "No contacts yet", NULL);
    ui_keys(f->list.count ? left : "Back", f->list.count ? open : NULL, more);
}

// --- Choosing a number for another Tool --------------------------------------

static void (*picked)(const char *number);

static void pick_open(int64_t now) { (void)now; chooser = (struct finder){0}; }

static enum app_action pick_key(enum handset_key k, int64_t now)
{
    (void)now;
    look(&chooser);
    if (k != HS_OK && k != HS_RIGHT) return finder_key(&chooser, k);
    if (!chooser.list.count) return APP_IGNORED;
    picked(at(&chooser, chooser.list.selected)->number);
    return APP_BACK;
}

static void pick_draw(int64_t now) { (void)now; finder_draw(&chooser, N_("Back"), N_("Choose"), NULL); }

// An app of its own, since Contacts itself may be open further down.
static const struct app pick_app = { .name = N_("Choose"), .open = pick_open, .key = pick_key, .draw = pick_draw };

void contacts_pick(void (*then)(const char *number))
{
    picked = then;
    app_go(&pick_app);
}

void contacts_add(const char *number) { app_show("contacts", number); }

// --- One person --------------------------------------------------------------

static enum { LIST, PERSON, EDIT, REMOVE } page, first; // Back leaves from the first one
static struct contact who;
static struct ui_list actions;
enum { CALL, MESSAGE, ON_SIGNAL, ON_TELEGRAM, CHANGE, DELETE, ACTIONS };
static const char *const action[] = {
    [CALL] = N_("Call"), [MESSAGE] = N_("Message"), [ON_SIGNAL] = N_("Call on Signal"), [ON_TELEGRAM] = N_("Call on Telegram"),
    [CHANGE] = N_("Edit"), [DELETE] = N_("Delete")
};
static int can[ACTIONS]; // A network only if they were met there

static int64_t chat_of(int a) { return a == ON_SIGNAL || a == ON_TELEGRAM ? talk_caller(who.number, a == ON_SIGNAL ? TALK_SIGNAL : TALK_TELEGRAM) : 0; }
static void collect(void)
{
    int chosen = actions.count ? can[actions.selected] : CALL; // Stays when others come and go
    actions.count = actions.selected = 0;
    for (int a = 0; a < ACTIONS; ++a) {
        if ((a == ON_SIGNAL || a == ON_TELEGRAM) && !chat_of(a)) continue;
        if (a == chosen) actions.selected = actions.count;
        can[actions.count++] = a;
    }
}

static void meet(const struct contact *c)
{
    who = *c;
    actions = (struct ui_list){0};
    collect();
    page = PERSON;
}

// To where this person was opened from. A new name may have moved them.
static enum app_action leave_person(void)
{
    if (first != LIST) return APP_BACK;
    page = LIST;
    for (int i = 0; i < people.list.count; ++i) {
        if (at(&people, i)->id != who.id) continue;
        people.list.selected = i;
        break;
    }
    return APP_DRAW;
}

// --- Changing and adding -----------------------------------------------------

static struct contact draft;
static struct ui_editor editor;
static bool on_number;

static void edit_field(bool number)
{
    on_number = number;
    if (number) ui_editor_open(&editor, draft.number, sizeof draft.number);
    else ui_editor_open(&editor, draft.name, sizeof draft.name);
    editor.digits = number;
}

static void edit(const struct contact *c)
{
    draft = *c;
    page = EDIT;
    edit_field(false);
}

// The signs of a number that the kit's digit field leaves out.
static bool insert(char c)
{
    size_t n = strlen(editor.text);
    if (n + 1 >= (size_t)editor.size) return false;
    memmove(editor.text + editor.cursor + 1, editor.text + editor.cursor, n + 1 - (size_t)editor.cursor);
    editor.text[editor.cursor++] = c;
    return true;
}

static enum app_action save(void)
{
    for (size_t n = strlen(draft.name); n && draft.name[n - 1] == ' ';) draft.name[--n] = 0;
    if (!*draft.name || !*draft.number) {
        edit_field(*draft.name != 0);
        editor.error = on_number ? N_("Enter a number") : N_("Enter a name");
        return APP_DRAW;
    }
    phone_contact_save(&draft);
    if (first == EDIT) return APP_BACK;
    page = who.id && who.id == draft.id ? PERSON : LIST;
    who = draft;
    return APP_DRAW;
}

static enum app_action edit_key(enum handset_key k, int64_t now)
{
    // The press already wrote a 0.
    if (on_number && k == HS_HOLD_0 && editor.cursor && editor.text[editor.cursor-1] == '0') {
        editor.text[editor.cursor-1] = '+';
        return APP_DRAW;
    }
    if (on_number && (k == HS_HOLD_0 || k == HS_STAR || k == HS_HASH))
        return insert(k == HS_HOLD_0 ? '+' : k == HS_STAR ? '*' : '#') ? APP_DRAW : APP_IGNORED;
    bool symbols = editor.symbol >= 0;
    enum ui_edit done = ui_editor_key(&editor, k, now);
    // One Back too many in an empty number must not lose the name.
    if (done == UI_EDIT_CANCEL && k == HS_BACK && on_number) edit_field(false);
    else if (done == UI_EDIT_CANCEL) {
        if (first == EDIT) return APP_BACK;
        page = draft.id ? PERSON : LIST;
    } else if (done == UI_EDIT_DONE && on_number) return save();
    else if (done == UI_EDIT_DONE || (!symbols && (k == HS_UP || k == HS_DOWN))) edit_field(!on_number);
    else if (done == UI_EDIT_IGNORED) return APP_IGNORED;
    return APP_DRAW;
}

static void field_draw(int y, const char *label, const char *text, bool on)
{
    ui_text(UI_PAD, y, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, on ? UI_ACCENT : UI_MUTED, label);
    y += ui_height(UI_SMALL) + 4;
    if (on) ui_editor_draw(&editor, y, FIELD_H);
    else {
        ui_box(8, y, UI_W - 16, FIELD_H, UI_LINE);
        ui_text(15, y + (FIELD_H - ui_height(UI_BODY))/2, UI_W - 30, UI_LEFT, UI_BODY, UI_INK, text);
    }
}

static void edit_draw(void)
{
    int step = ui_height(UI_SMALL) + 4 + FIELD_H + 14, y = UI_TOP + 10;
    ui_title(draft.id ? T("Edit") : T("New contact"));
    field_draw(y + step, T("Number"), draft.number, on_number);
    ui_editor_hint(&editor, y + 2*step - 4);
    // Last, so that its symbols lie over the rest.
    field_draw(y, T("Name"), draft.name, !on_number);
    ui_keys("Cancel", on_number ? "Save" : "Next", "Delete");
}

// --- The Tool ----------------------------------------------------------------

static void open(int64_t now)
{
    (void)now;
    people = (struct finder){0};
    page = first = LIST;
}

static bool known(const char *number, struct contact *out)
{
    struct finder all = {0};
    look(&all);
    for (int i = 0; i < all.list.count; ++i)
        if (phone_same_number((*out = *at(&all, i)).number, number)) return true;
    return false;
}

static void show(const char *number)
{
    struct contact c;
    if (!*number) page = LIST;
    else if (known(number, &c)) meet(&c);
    else {
        c = (struct contact){0};
        COPY(c.number, number);
        edit(&c);
    }
    first = page;
}

static enum app_action list_key(enum handset_key k, int64_t now)
{
    const struct contact *c = people.list.count ? at(&people, people.list.selected) : NULL;
    if (k == HS_RIGHT_SOFT) edit(&(struct contact){0});
    else if (c && (k == HS_OK || k == HS_RIGHT)) meet(c);
    else if (c && k == HS_CALL) calls_dial(c->number, now);
    else if (c && k == HS_LEFT_SOFT) app_show("messages", c->number);
    else return finder_key(&people, k);
    return APP_DRAW;
}

static enum app_action person_key(enum handset_key k, int64_t now)
{
    if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) return leave_person();
    collect();
    if (ui_list_key(&actions, k)) return APP_DRAW;
    // Not with Right: pressing it twice in the list would make a call.
    int chosen = k == HS_CALL ? CALL : k == HS_OK ? can[actions.selected] : -1;
    if (chosen == CALL) calls_dial(who.number, now);
    else if (chosen == MESSAGE) app_show("messages", who.number);
    else if (chosen == ON_SIGNAL || chosen == ON_TELEGRAM) calls_chat(chat_of(chosen), false, now);
    else if (chosen == CHANGE) edit(&who);
    else if (chosen == DELETE) page = REMOVE;
    else return APP_IGNORED;
    return APP_DRAW;
}

static enum app_action remove_key(enum handset_key k)
{
    if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) page = PERSON;
    else if (k == HS_OK) {
        phone_contact_delete(who.id);
        return leave_person();
    } else return APP_IGNORED;
    return APP_DRAW;
}

static enum app_action key(enum handset_key k, int64_t now)
{
    look(&people);
    return page == LIST ? list_key(k, now) : page == PERSON ? person_key(k, now) : page == EDIT ? edit_key(k, now) : remove_key(k);
}

static void action_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->text = T(action[can[i]]);
}

static void person_draw(void)
{
    phone_contact(who.id, &who); // Somebody else may have changed it
    collect();
    int step = setting(SET_large_text) ? 43 : 37, room = (UI_BOTTOM - UI_TOP - ui_height(UI_BOLD) - 8)/step;
    int top = UI_BOTTOM - (actions.count < room ? actions.count : room)*step;
    ui_title(who.name);
    ui_text(UI_PAD, UI_TOP + (top - UI_TOP - ui_height(UI_BOLD))/2, UI_W - 2*UI_PAD, UI_LEFT, UI_BOLD, UI_INK, calls_number(who.number));
    ui_list_draw_in(&actions, 1, top, UI_BOTTOM, action_row, NULL);
    ui_keys("Back", "Choose", NULL);
}

static void draw(int64_t now)
{
    (void)now;
    if (page == LIST) finder_draw(&people, N_("Message"), N_("Open"), N_("New"));
    else if (page == PERSON) person_draw();
    else if (page == EDIT) edit_draw();
    else {
        char ask[PHONE_NAME + 40];
        snprintf(ask, sizeof ask, T("Delete %s?"), who.name);
        ui_confirm(UI_ICON_DELETE, ask, T("This can't be undone. Messages and calls stay."));
        ui_keys("Back", "Delete", NULL);
    }
}

static int64_t next(int64_t now)
{
    if (page != EDIT) return APP_IDLE;
    if (ui_editor_tick(&editor, now)) return now;
    int64_t due = ui_editor_due(&editor);
    return due ? due : APP_IDLE;
}

static bool typing(void) { return page == EDIT && (on_number || ui_editor_holds(&editor)); }

const struct app contacts_app = {
    .name = N_("Contacts"), .open = open, .key = key, .draw = draw, .next = next, .typing = typing, .show = show
};
