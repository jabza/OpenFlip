// A person or a group, and the settings.
#include "calls.h"
#include "contacts.h"
#include "lang.h"
#include "messages.h"
#include "text.h"
#include "ui.h"
#include "flipchat.h"
#include <stdio.h>
#include <string.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

// --- a person or a group ---

static int64_t chat;
static struct ui_list rows;
static const int spans[] = { 0, 86400, 7*86400, 90*86400 };
static const char *const span_names[] = { N_("Off"), N_("1 day"), N_("7 days"), N_("90 days") };
static enum { READS, SURE, NAMES, SAFETY } does;
static struct ui_editor editor;
static char name[FC_NAME];
static int64_t leaves;            // The member who would be taken out, or 0 for the owner

// A group has its people below, and a person what can be done about them.
enum row { VANISH, NEW_CONTACT, COMPARE, BLOCK, RENAME, INVITE, MEMBER };
static enum row list_[8];

static enum row row_of(int i) { return i < rows.count && i < (int)COUNT(list_) ? list_[i] : MEMBER; }
static int fixed;                 // Rows before the people
static void fill(const struct fc_chat *c, const struct fc_info *info)
{
    char known[FC_NAME];
    int n = 0;
    list_[n++] = VANISH;
    if (c->group) {
        if (info->may_name) list_[n++] = RENAME;
        if (info->may_add) list_[n++] = INVITE;
    } else {
        if (*c->number && !phone_name(c->number, known)) list_[n++] = NEW_CONTACT;
        if (*info->safety) list_[n++] = COMPARE;
        list_[n++] = BLOCK;
    }
    fixed = n;
    while (n < (int)COUNT(list_)) list_[n++] = MEMBER;
    rows.count = fixed + (c->group ? info->members : 0);
}

void info_open(int64_t id)
{
    chat = id;
    rows = (struct ui_list){0};
    does = READS;
}

static int span_of(int seconds)
{
    int i = COUNT(spans) - 1;
    while (i && seconds < spans[i]) --i;
    return i;
}

static void do_it(const struct fc_chat *c, const struct fc_info *info)
{
    if (!c->group) fc_mark(chat, FC_BLOCK, !info->blocked);
    else if (leaves) fc_group_remove(chat, leaves);
    else fc_leave(chat);
    does = READS;
}

static void invited(const char *number) { fc_group_add(chat, number); }

// The person in the chosen row
static bool chosen(struct fc_member *m) { return rows.selected >= fixed && fc_members(chat, rows.selected - fixed, m); }

static enum info_did name_key(enum handset_key k, int64_t now)
{
    enum ui_edit did = ui_editor_key(&editor, k, now);
    if (did == UI_EDIT_DONE && *name) fc_group_name(chat, name);
    if (did == UI_EDIT_CANCEL || (did == UI_EDIT_DONE && *name)) does = READS;
    return INFO_STAYS;
}

enum info_did info_key(enum handset_key k, int64_t now)
{
    struct fc_chat c = {0};
    struct fc_info info = {0};
    struct fc_member m;
    bool back = k == HS_BACK || k == HS_LEFT;
    fc_chat(chat, &c);
    fc_info(chat, &info);
    fill(&c, &info);
    if (does == NAMES) return name_key(k, now);
    if (does != READS) {
        if (back) does = READS;
        else if (k == HS_OK && does == SURE) do_it(&c, &info);
        return INFO_STAYS;
    }
    if (ui_list_key(&rows, k)) return INFO_STAYS;
    if (back) return INFO_LEAVES;
    if (k == HS_RIGHT_SOFT && c.group && !c.closed) {
        leaves = chosen(&m) && !m.me && info.admin ? m.id : 0;
        does = SURE;
    }
    if (k != HS_OK) return INFO_STAYS;
    switch (row_of(rows.selected)) {
    case VANISH: fc_vanish(chat, spans[(span_of(info.vanish) + 1) % COUNT(spans)]); break;
    case NEW_CONTACT: contacts_add(c.number); break;
    case COMPARE: does = SAFETY; break;
    case BLOCK:
        if (info.blocked) do_it(&c, &info);
        else does = SURE;
        break;
    case RENAME:
        COPY(name, c.name);
        ui_editor_open(&editor, name, sizeof name);
        does = NAMES;
        break;
    case INVITE: contacts_pick(invited); break;
    case MEMBER: if (chosen(&m) && !m.me && *m.number) return INFO_WRITES; break;
    }
    return INFO_STAYS;
}

// Whom INFO_WRITES is about
void info_who(char number[FC_NUMBER])
{
    struct fc_member m;
    snprintf(number, FC_NUMBER, "%s", chosen(&m) ? m.number : "");
}

static void info_row(int i, struct ui_row *out, void *ctx)
{
    const struct fc_info *info = ctx;
    static struct fc_member m;
    switch (row_of(i)) {
    case VANISH:
        out->text = T("Messages go after");
        out->tag = T(span_names[span_of(info->vanish)]);
        break;
    case NEW_CONTACT: out->text = T("Add to Contacts"); break;
    case COMPARE: out->text = T("Safety number"); out->mark = UI_MORE; break;
    case BLOCK: out->text = T("Blocked"); out->mark = info->blocked ? UI_ON : UI_OFF; break;
    case RENAME: out->text = T("Change the name"); break;
    case INVITE: out->text = T("Add somebody"); out->mark = UI_MORE; break;
    case MEMBER:
        if (!fc_members(chat, i - fixed, &m)) break;
        out->text = m.me ? T("You") : m.name;
        out->tag = m.admin ? T("Admin") : NULL;
    }
}

static const char *centre(const struct fc_info *info)
{
    struct fc_member m;
    switch (row_of(rows.selected)) {
    case VANISH: case RENAME: return "Change";
    case NEW_CONTACT: case INVITE: return "Add";
    case COMPARE: return "Show";
    case BLOCK: return info->blocked ? "Unblock" : "Block";
    default: return chosen(&m) && !m.me && *m.number ? "Write" : NULL;
    }
}

static void draw_safety(const struct fc_info *info)
{
    int w = UI_W - 2*UI_PAD, y = UI_TOP + 14;
    y = ui_para(24, y, UI_W - 48, UI_CENTRE, UI_BODY, UI_INK, info->safety) + 12;
    ui_para(UI_PAD, y, w, UI_LEFT, UI_SMALL, UI_MUTED, T("If Signal shows the same on their phone, nobody is listening in."));
    ui_keys(NULL, NULL, NULL);
}

void info_draw(int64_t now)
{
    (void)now;
    struct fc_chat c = {0};
    struct fc_info info = {0};
    struct fc_member m;
    char about[sizeof info.about], line[80];
    fc_chat(chat, &c);
    fc_info(chat, &info);
    fill(&c, &info);
    ui_title(c.name);
    if (does == SAFETY) {
        draw_safety(&info);
        return;
    }
    if (does == NAMES) {
        int h = ui_height(UI_BODY) + 14;
        ui_editor_draw(&editor, UI_TOP + 12, h);
        ui_editor_hint(&editor, UI_TOP + 18 + h);
        ui_keys(NULL, *name ? "Save" : NULL, UI_ERASE);
        return;
    }
    if (does == SURE) {
        bool out = c.group && leaves && chosen(&m);
        ui_confirm(UI_ICON_WARNING, out ? "Take out of the group?" : c.group ? "Leave this group?" : "Block this person?",
                   out ? m.name : c.group ? T("The others see that you left.") : T("Their messages and calls no longer come."));
        ui_keys(NULL, out ? "Take out" : c.group ? "Leave|group" : "Block", NULL);
        return;
    }
    int y = UI_TOP + 8, w = UI_W - 2*UI_PAD;
    if (c.group) snprintf(line, sizeof line, T("%d people"), info.members);
    else COPY(line, calls_number(c.number));
    ui_icon(UI_PAD, y + (ui_height(UI_BODY) - 14)/2, UI_S, chat_net_icon(c.net), UI_MUTED);
    y = ui_text(UI_PAD + 22, y, w - 22, UI_LEFT, UI_BODY, UI_INK, *line ? line : chat_net(c.net)) + 4;
    COPY(about, info.about);
    readable(about);
    if (*about) {
        const char *text = about;
        char one[120];
        for (int i = 0; i < 3 && take_line(&text, one, sizeof one, w, UI_SMALL); ++i) y = ui_text(UI_PAD, y, w, UI_LEFT, UI_SMALL, UI_MUTED, one) + 2;
    }
    ui_list_draw_in(&rows, 1, y + 6, UI_BOTTOM, info_row, &info);
    bool other = chosen(&m) && !m.me && info.admin;
    ui_keys(NULL, centre(&info), !c.group || c.closed ? NULL : other ? "Take out" : "Leave|group");
}

// --- settings ---

enum { ACCOUNT, STAY = FC_NETS, LOAD, RECEIPTS, GROUPS, STORAGE, ROWS }; // A row for each network first
static struct ui_list choices;
static bool asks;

void choices_open(void)
{
    choices = (struct ui_list){ .count = ROWS };
    asks = false;
}

enum fc_net choices_net(void) { return (enum fc_net)choices.selected; }

static enum fc_link link_of(int i)
{
    struct fc_account a;
    fc_account((enum fc_net)i, &a);
    return a.link;
}

enum choice_did choices_key(enum handset_key k, int64_t now)
{
    static const struct { enum fc_choice choice; int count; } of[] = {
        [STAY] = { FC_STAY, 3 }, [LOAD] = { FC_LOAD, 3 }, [RECEIPTS] = { FC_RECEIPTS, 2 }, [GROUPS] = { FC_GROUPS, 2 }
    };
    (void)now;
    int i = choices.selected;
    if (asks) {
        if (k == HS_OK && i < STAY) fc_sign_out((enum fc_net)i);
        else if (k == HS_OK) fc_tidy();
        if (k == HS_OK || k == HS_BACK || k == HS_LEFT) asks = false;
        return CHOICE_STAYS;
    }
    if (ui_list_key(&choices, k)) return CHOICE_STAYS;
    if (k == HS_BACK || k == HS_LEFT) return CHOICE_LEAVES;
    if (k != HS_OK) return CHOICE_STAYS;
    if (i < STAY && link_of(i) != FC_IN) return CHOICE_JOINS;
    if (i == STORAGE || i < STAY) asks = true;
    else fc_choose(of[i].choice, (fc_choice(of[i].choice) + 1) % of[i].count);
    return CHOICE_STAYS;
}

static void choice_row(int i, struct ui_row *out, void *ctx)
{
    const struct fc_status *s = ctx;
    static const char *const stays[] = { N_("At once"), N_("Every 15 minutes"), N_("Only while it's open") };
    static const char *const loads[] = { N_("Always"), N_("On Wi-Fi"), N_("When I ask") };
    static char size[16];
    static struct fc_account a;
    switch (i) {
    case FC_SIGNAL: case FC_TELEGRAM:
        fc_account((enum fc_net)i, &a);
        out->text = chat_net((enum fc_net)i);
        out->detail = a.link != FC_IN ? T("Not joined yet") : *a.number ? calls_number(a.number) : a.name;
        if (a.link != FC_IN) out->mark = UI_MORE;
        break;
    case STAY: out->text = T("New messages come"); out->detail = T(stays[fc_choice(FC_STAY)]); break;
    case LOAD: out->text = T("Load pictures"); out->detail = T(loads[fc_choice(FC_LOAD)]); break;
    case RECEIPTS: out->text = T("Show what I read"); out->detail = T("To the senders"); out->mark = fc_choice(FC_RECEIPTS) ? UI_ON : UI_OFF; break;
    case GROUPS: out->text = T("Sound for groups"); out->detail = T("Always for people"); out->mark = fc_choice(FC_GROUPS) ? UI_ON : UI_OFF; break;
    default:
        snprintf(size, sizeof size, "%.1f MB", (double)s->size/1e6);
        out->text = T("Pictures and sounds");
        out->detail = size;
    }
}

void choices_draw(int64_t now)
{
    (void)now;
    struct fc_status s;
    int i = choices.selected;
    bool account = i < STAY;
    fc_status(&s);
    ui_title(T("Settings"));
    if (asks) {
        char what[64] = "";
        if (account) snprintf(what, sizeof what, T("Sign out of %s?"), chat_net((enum fc_net)i));
        ui_confirm(account ? chat_net_icon((enum fc_net)i) : UI_ICON_DELETE, account ? what : "Delete pictures and sounds?",
                   i == FC_SIGNAL ? T("Its chats go from this phone for good.") : account ? T("Its chats go from this phone. Telegram keeps them.") : T("You can load most of them again."));
        ui_keys(NULL, account ? "Sign out" : "Delete", NULL);
        return;
    }
    ui_list_draw(&choices, 2, choice_row, &s);
    ui_keys(NULL, i == STORAGE ? "Delete" : !account ? "Change" : link_of(i) == FC_IN ? "Sign out" : "Join", NULL);
}
