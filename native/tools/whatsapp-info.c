// A person or a group, and the settings.
#include "calls.h"
#include "lang.h"
#include "messages.h"
#include "text.h"
#include "ui.h"
#include "whatsapp.h"
#include <stdio.h>
#include <string.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

// --- a person or a group ---

static int64_t chat;
static struct ui_list rows;
static bool sure;
static const int spans[] = { 0, 86400, 7*86400, 90*86400 };
static const char *const span_names[] = { N_("Off"), N_("1 day"), N_("7 days"), N_("90 days") };
enum { VANISH, BLOCK, FIRST_MEMBER = BLOCK }; // A group has members where a person can be blocked.

void info_open(int64_t id)
{
    chat = id;
    rows = (struct ui_list){0};
    sure = false;
}

static int span_of(int seconds)
{
    int i = COUNT(spans) - 1;
    while (i && seconds < spans[i]) --i;
    return i;
}

static void leave_or_block(const struct wa_chat *c, const struct wa_info *info)
{
    if (c->group) wa_leave(chat);
    else wa_mark(chat, WA_BLOCK, !info->blocked);
    sure = false;
}

bool info_key(enum handset_key k, int64_t now)
{
    (void)now;
    struct wa_chat c = {0};
    struct wa_info info = {0};
    wa_chat(chat, &c);
    wa_info(chat, &info);
    if (sure) {
        if (k == HS_OK) leave_or_block(&c, &info);
        else if (k == HS_BACK || k == HS_LEFT) sure = false;
        return true;
    }
    if (ui_list_key(&rows, k)) return true;
    if (k == HS_BACK || k == HS_LEFT) return false;
    if (k == HS_RIGHT_SOFT && c.group && !c.closed) sure = true;
    if (k != HS_OK) return true;
    if (rows.selected == VANISH) wa_vanish(chat, spans[(span_of(info.vanish) + 1) % COUNT(spans)]);
    else if (!c.group) {
        if (info.blocked) leave_or_block(&c, &info);
        else sure = true;
    }
    return true;
}

static void info_row(int i, struct ui_row *out, void *ctx)
{
    const struct wa_info *info = ctx;
    static struct wa_member m;
    struct wa_chat c = {0};
    wa_chat(chat, &c);
    if (i == VANISH) {
        out->text = T("Messages go after");
        out->tag = T(span_names[span_of(info->vanish)]);
    } else if (!c.group) {
        out->text = T("Blocked");
        out->mark = info->blocked ? UI_ON : UI_OFF;
    } else if (wa_members(chat, i - FIRST_MEMBER, &m)) {
        out->text = m.me ? T("You") : m.name;
        out->tag = m.admin ? T("Admin") : NULL;
    }
}

void info_draw(int64_t now)
{
    (void)now;
    struct wa_chat c = {0};
    struct wa_info info = {0};
    char about[sizeof info.about], line[64];
    wa_chat(chat, &c);
    wa_info(chat, &info);
    ui_title(c.name);
    if (sure) {
        ui_confirm(UI_ICON_WARNING, c.group ? "Leave this group?" : "Block this person?",
                   c.group ? T("The others see that you left.") : T("Their messages and calls no longer come."));
        ui_keys(NULL, c.group ? "Leave|group" : "Block", NULL);
        return;
    }
    int y = UI_TOP + 8, w = UI_W - 2*UI_PAD;
    if (c.group) snprintf(line, sizeof line, T("%d people"), info.members);
    else COPY(line, calls_number(c.number));
    y = ui_text(UI_PAD, y, w, UI_LEFT, UI_BODY, UI_INK, line) + 4;
    COPY(about, info.about);
    readable(about);
    if (*about) {
        const char *text = about;
        char one[120];
        for (int i = 0; i < 3 && take_line(&text, one, sizeof one, w, UI_SMALL); ++i) y = ui_text(UI_PAD, y, w, UI_LEFT, UI_SMALL, UI_MUTED, one) + 2;
    }
    rows.count = c.group ? FIRST_MEMBER + info.members : BLOCK + 1;
    ui_list_draw_in(&rows, 1, y + 6, UI_BOTTOM, info_row, &info);
    ui_keys(NULL, rows.selected == VANISH ? "Change" : c.group ? NULL : info.blocked ? "Unblock" : "Block", c.group && !c.closed ? "Leave|group" : NULL);
}

// --- settings ---

enum { STAY, LOAD, RECEIPTS, GROUPS, STORAGE, UNLINK, ROWS };
static struct ui_list choices;
static int asked;

void choices_open(void)
{
    choices = (struct ui_list){ .count = ROWS };
    asked = 0;
}

bool choices_key(enum handset_key k, int64_t now)
{
    static const struct { enum wa_choice choice; int count; } of[] = {
        [STAY] = { WA_STAY, 3 }, [LOAD] = { WA_LOAD, 3 }, [RECEIPTS] = { WA_RECEIPTS, 2 }, [GROUPS] = { WA_GROUPS, 2 }
    };
    (void)now;
    int i = choices.selected;
    if (asked) {
        if (k == HS_OK && asked == UNLINK) wa_unlink();
        else if (k == HS_OK) wa_tidy();
        if (k == HS_OK || k == HS_BACK || k == HS_LEFT) asked = 0;
        return true;
    }
    if (ui_list_key(&choices, k)) return true;
    if (k == HS_BACK || k == HS_LEFT) return false;
    if (k != HS_OK) return true;
    if (i == STORAGE || i == UNLINK) asked = i;
    else wa_choose(of[i].choice, (wa_choice(of[i].choice) + 1) % of[i].count);
    return true;
}

static void choice_row(int i, struct ui_row *out, void *ctx)
{
    const struct wa_status *s = ctx;
    static const char *const stays[] = { N_("Always. Uses more battery"), N_("Every 15 minutes"), N_("Only while it's open") };
    static const char *const loads[] = { N_("Always"), N_("On Wi-Fi"), N_("When I ask") };
    static char size[16];
    switch (i) {
    case STAY: out->text = T("Look for messages"); out->detail = T(stays[wa_choice(WA_STAY)]); break;
    case LOAD: out->text = T("Load pictures"); out->detail = T(loads[wa_choice(WA_LOAD)]); break;
    case RECEIPTS: out->text = T("Show what I read"); out->detail = T("To the people who wrote it"); out->mark = wa_choice(WA_RECEIPTS) ? UI_ON : UI_OFF; break;
    case GROUPS: out->text = T("Sound for groups"); out->detail = T("People always make one"); out->mark = wa_choice(WA_GROUPS) ? UI_ON : UI_OFF; break;
    case STORAGE:
        snprintf(size, sizeof size, "%.1f MB", (double)s->size/1e6);
        out->text = T("Pictures and sounds");
        out->detail = size;
        break;
    default:
        out->text = T("Unlink this phone");
        out->detail = *s->number ? calls_number(s->number) : s->name;
    }
}

void choices_draw(int64_t now)
{
    (void)now;
    struct wa_status s;
    wa_status(&s);
    ui_title("WhatsApp");
    if (asked) {
        ui_confirm(asked == UNLINK ? UI_ICON_LINK : UI_ICON_DELETE, asked == UNLINK ? "Unlink this phone?" : "Delete pictures and sounds?",
                   asked == UNLINK ? T("All chats go from this phone. They stay on your other one.") : T("You can load them again."));
        ui_keys(NULL, asked == UNLINK ? "Unlink" : "Delete", NULL);
        return;
    }
    ui_list_draw(&choices, 2, choice_row, &s);
    ui_keys(NULL, choices.selected == STORAGE ? "Delete" : choices.selected == UNLINK ? "Unlink" : "Change", NULL);
}
