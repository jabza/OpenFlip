// The calls of the past, newest first, and a page for each. Phone shows them
// until a number is typed. Calls over Signal and Telegram stand between the others.
#include "recents.h"
#include "calls.h"
#include "contacts.h"
#include "lang.h"
#include "phone/phone.h"
#include "platform.h"
#include "settings.h"
#include "talk/talk.h"
#include "text.h"
#include "tools/messages.h"
#include "ui.h"
#include "when.h"
#include <stdio.h>
#include <string.h>

enum { WINDOW = 8, MOST = 600 };
struct past {
    struct call_record c;
    int64_t chat;      // If it went over a network
    enum talk_net net;
};
static struct past window[WINDOW];
static struct { bool chat; short i; } order[MOST]; // Which list the next one is in, and where
static int total;
static int window_from, window_size;
static struct ui_list list;
static struct past chosen; // Stays chosen while newer calls arrive above it
static enum { LIST, CALL_PAGE, REMOVE, CLEAR } page;
static bool fresh; // Not shown since Phone was opened, so missed calls are still news

static const struct kind { enum ui_icon icon; const char *name; } kinds[] = {
    [RECORD_OUT] = { UI_ICON_CALL_OUT, N_("Outgoing") }, [RECORD_IN] = { UI_ICON_CALL_IN, N_("Incoming") },
    [RECORD_MISSED] = { UI_ICON_CALL_MISSED, N_("Missed") }, [RECORD_DECLINED] = { UI_ICON_CLOSE, N_("Declined") }
};

static bool chat_call_at(int i, struct past *out)
{
    struct talk_message m;
    struct talk_chat c;
    *out = (struct past){0};
    if (!talk_past_call(i, &out->chat, &m) || !talk_chat(out->chat, &c)) return false;
    out->net = c.net;
    out->c = (struct call_record){ .id = m.id, .when = m.when, .seconds = m.seconds, .seen = true,
                                   .kind = m.state != TALK_RECEIVED ? RECORD_OUT : m.seconds ? RECORD_IN : m.heard ? RECORD_DECLINED : RECORD_MISSED };
    COPY(out->c.number, c.number);
    COPY(out->c.name, c.name);
    return true;
}

// Puts both lists in one order. Only when one of them changed, as it reads them all.
static void arrange(void)
{
    static struct { int phones, chats; int64_t phone, chat; } was;
    struct call_record some[WINDOW];
    struct past chat;
    int phones = phone_record_count(), chats = talk_past_calls();
    bool more = chats && chat_call_at(0, &chat);
    int64_t newest = phones && phone_records(0, some, 1) ? some[0].id : 0;
    if (phones == was.phones && chats == was.chats && newest == was.phone && (more ? chat.c.id : 0) == was.chat) return;
    was.phones = phones, was.chats = chats, was.phone = newest, was.chat = more ? chat.c.id : 0;
    int have = 0, from = 0, p = 0, c = 0;
    for (total = 0; total < MOST; ++total) {
        if (p == from + have) { from = p; have = phone_records(p, some, WINDOW); }
        bool phone = p < from + have;
        if (!phone && !more) break;
        bool net = more && (!phone || chat.c.when > some[p - from].when);
        order[total].chat = net;
        order[total].i = (short)(net ? c++ : p++);
        if (net) more = chat_call_at(c, &chat);
    }
}

static const struct past *at(int i)
{
    static const struct past none;
    if (i < window_from || i >= window_from + window_size) {
        window_from = i - i % WINDOW;
        for (window_size = 0; window_size < WINDOW && window_from + window_size < total; ++window_size) {
            struct past *w = &window[window_size];
            *w = (struct past){0};
            if (order[window_from + window_size].chat) chat_call_at(order[window_from + window_size].i, w);
            else phone_records(order[window_from + window_size].i, &w->c, 1);
        }
    }
    return i < window_from + window_size ? &window[i - window_from] : &none;
}
static bool same(const struct past *a, const struct past *b) { return a->c.id == b->c.id && a->chat == b->chat; }

static void choose(int i)
{
    list.selected = i;
    chosen = *at(i);
}

// For each key and draw. Only a few calls are in memory at a time.
static void look(void)
{
    window_size = 0;
    arrange();
    list.count = total;
    if (!list.count) page = LIST;
    if (list.selected >= list.count) list.selected = list.count ? list.count - 1 : 0;
    if (!list.count || same(at(list.selected), &chosen)) return;
    for (int i = 0; i < list.count; ++i) if (same(at(i), &chosen)) { choose(i); return; }
    page = LIST; // It's gone. The next one took its row.
    choose(list.selected);
}

// The same way as last time
static void call_again(int64_t now)
{
    if (chosen.chat) calls_chat(chosen.chat, false, now);
    else calls_dial(chosen.c.number, now);
}
static void write_to(void)
{
    char key[TALK_KEY];
    if (chosen.chat) talk_key(chosen.chat, key, sizeof key);
    app_show("messages", chosen.chat ? key : chosen.c.number);
}

static const char *who(const struct call_record *c)
{
    return *c->name ? c->name : *c->number ? calls_number(c->number) : T("Private number");
}

void recents_open(void)
{
    page = LIST;
    list = (struct ui_list){0};
    window_size = 0;
    arrange();
    choose(0);
    fresh = true;
}

bool recents_list(void) { return page == LIST; }

void recents_show(const char *number)
{
    page = LIST;
    look();
    for (int i = 0; i < list.count; ++i)
        if (phone_same_number(at(i)->c.number, number)) { choose(i); return; }
}

// --- One call ----------------------------------------------------------------

enum { CALL, MESSAGE, PERSON, DELETE, DELETE_ALL, ACTIONS };
static int actions[ACTIONS];  // A withheld number can only be deleted
static struct ui_list menu;

static void collect(void)
{
    menu.count = 0;
    for (int i = CALL; i < ACTIONS; ++i) {
        bool can = i == PERSON ? *chosen.c.number != 0 : i >= DELETE || chosen.chat || *chosen.c.number;
        if (can) actions[menu.count++] = i;
    }
}

static enum app_action call_key(enum handset_key k, int64_t now)
{
    collect();
    if (ui_list_key(&menu, k)) return APP_DRAW;
    // Not with Right: pressing it twice in the list would make a call.
    int action = k == HS_CALL ? CALL : k == HS_OK ? actions[menu.selected] : -1;
    if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) page = LIST;
    else if (action == CALL) call_again(now);
    else if (action == MESSAGE) write_to();
    else if (action == PERSON) contacts_add(chosen.c.number);
    else if (action == DELETE) page = REMOVE;
    else if (action == DELETE_ALL) page = CLEAR;
    else return APP_IGNORED;
    return APP_DRAW;
}

static void action_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static const char *const names[] = { [CALL] = N_("Call"), [MESSAGE] = N_("Message"), [PERSON] = N_("Contact"),
                                         [DELETE] = N_("Delete"), [DELETE_ALL] = N_("Delete all calls") };
    char name[PHONE_NAME];
    bool known = chosen.chat ? phone_name(chosen.c.number, name) : *chosen.c.name != 0; // Networks tell names too.
    out->text = actions[i] == PERSON && !known ? T("Add to contacts") : T(names[actions[i]]);
}

static void call_draw(int64_t now)
{
    char day[48], text[12], length[12] = "", how[64];
    int step = setting(SET_large_text) ? 43 : 37, w = UI_W - 2*UI_PAD, y = UI_TOP + 8;
    chosen = *at(list.selected); // The name may be new
    collect();
    const struct call_record *c = &chosen.c;
    when_day(day, sizeof day, c->when, wall_clock(now));
    when_time(text, sizeof text, c->when);
    strcat(strcat(day, " "), text);
    if (c->seconds) when_length(length, sizeof length, c->seconds);
    ui_title(who(c));
    if (*c->name && *c->number) y = ui_text(UI_PAD, y, w, UI_LEFT, UI_SMALL, UI_INK, calls_number(c->number)) + 2;
    ui_text(UI_PAD, y, w, UI_RIGHT, UI_SMALL, UI_MUTED, length);
    snprintf(how, sizeof how, "%s%s%s", T(kinds[c->kind].name), chosen.chat ? ", " : "", chosen.chat ? chat_net(chosen.net) : "");
    y = ui_text(UI_PAD, y, w, UI_LEFT, UI_SMALL, UI_MUTED, how) + 2;
    y = ui_text(UI_PAD, y, w, UI_LEFT, UI_SMALL, UI_MUTED, day) + 8;
    int top = UI_BOTTOM - ACTIONS*step; // Large text leaves room for four, which scroll
    ui_list_draw_in(&menu, 1, top < y ? UI_BOTTOM - (ACTIONS - 1)*step : top, UI_BOTTOM, action_row, NULL);
    ui_keys("Back", "Choose", NULL);
}

// --- The list ----------------------------------------------------------------

static enum app_action list_key(enum handset_key k, int64_t now)
{
    if (k == HS_BACK || k == HS_LEFT || (k == HS_LEFT_SOFT && !list.count)) return APP_BACK;
    if (k == HS_RIGHT_SOFT) app_show("contacts", "");
    if (k == HS_RIGHT_SOFT) return APP_DRAW;
    if (!list.count) return APP_IGNORED;
    if (ui_list_key(&list, k)) choose(list.selected);
    else if (k == HS_CALL) call_again(now);
    else if (k == HS_LEFT_SOFT && (chosen.chat || *chosen.c.number)) write_to();
    else if (k == HS_OK || k == HS_RIGHT) {
        menu = (struct ui_list){0};
        page = CALL_PAGE;
    } else return APP_IGNORED;
    return APP_DRAW;
}

static void call_row(int i, struct ui_row *out, void *ctx)
{
    static char when[20], how[48];
    char length[12] = "";
    const struct past *p = at(i);
    const struct call_record *c = &p->c;
    when_short(when, sizeof when, c->when, *(const int64_t *)ctx);
    if (c->seconds) when_length(length, sizeof length, c->seconds);
    snprintf(how, sizeof how, "%s%s%s", T(kinds[c->kind].name), *length ? "  " : "", length);
    *out = (struct ui_row){ .icon = kinds[c->kind].icon, .text = who(c), .detail = how, .tag = when, .strong = c->kind == RECORD_MISSED };
    if (p->chat) out->sign = chat_net_icon(p->net);
}

static void list_draw(int64_t now)
{
    int64_t today = wall_clock(now);
    const struct call_trouble *trouble = calls_trouble();
    if (fresh) phone_records_seen(0);
    fresh = false;
    if (list.count) ui_list_draw(&list, 2, call_row, &today);
    else ui_empty(UI_ICON_PHONE, trouble ? trouble->what : "No calls yet", trouble ? T("Emergency calls work.") : NULL);
    ui_keys(!list.count ? "Back" : at(list.selected)->chat || *at(list.selected)->c.number ? "Message" : NULL, list.count ? "Open" : NULL, "Contacts");
}

// --- Both --------------------------------------------------------------------

static enum app_action confirm_key(enum handset_key k)
{
    bool all = page == CLEAR;
    if (k == HS_OK) {
        int64_t chat;
        static struct talk_message m;
        if (all || !chosen.chat) phone_record_delete(all ? 0 : chosen.c.id);
        if (chosen.chat && !all) talk_delete(chosen.c.id, false);
        for (int i = all ? talk_past_calls() : 0; i--;) if (talk_past_call(i, &chat, &m)) talk_delete(m.id, false);
    }
    if (k != HS_OK && k != HS_BACK && k != HS_LEFT && k != HS_LEFT_SOFT) return APP_IGNORED;
    page = k == HS_OK ? LIST : CALL_PAGE;
    return APP_DRAW;
}

enum app_action recents_key(enum handset_key k, int64_t now)
{
    look();
    return page == LIST ? list_key(k, now) : page == CALL_PAGE ? call_key(k, now) : confirm_key(k);
}

void recents_draw(int64_t now)
{
    look();
    if (page == LIST) list_draw(now);
    else if (page == CALL_PAGE) call_draw(now);
    else {
        if (page == CLEAR) ui_confirm(UI_ICON_DELETE, "Delete all calls?", T("This can't be undone. Contacts and messages stay."));
        else ui_confirm(UI_ICON_DELETE, "Delete this call?", T("This can't be undone."));
        ui_keys("Back", "Delete", NULL);
    }
}
