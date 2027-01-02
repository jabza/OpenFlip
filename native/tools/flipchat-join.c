// Joining Signal or Telegram on this phone. What is asked for next comes from the
// service, since each network has its own way.
#include "app.h"
#include "calls.h"
#include "lang.h"
#include "text.h"
#include "ui.h"
#include "flipchat.h"
#include <stdio.h>
#include <string.h>

enum { ROW_MS = 1000 };
static enum { WHICH, NUMBER, STEPS } page;
static enum fc_net net;
static bool alone;               // Only this network is asked about, and Back leaves
static enum fc_step step;        // The one that the field is for
static struct ui_list nets;
static struct ui_editor editor;
static char number[FC_NUMBER], text[FC_HINT];

const char *chat_net(enum fc_net which) { return which == FC_SIGNAL ? "Signal" : "Telegram"; }
enum ui_icon chat_net_icon(enum fc_net which) { return which == FC_SIGNAL ? UI_ICON_ON_SIGNAL : UI_ICON_ON_TELEGRAM; }

static void ask_number(enum fc_net which)
{
    net = which;
    page = NUMBER;
    ui_editor_open(&editor, number, sizeof number);
    editor.digits = true;
}

void join_open(void)
{
    page = WHICH;
    alone = false;
    *number = 0;
    nets = (struct ui_list){ .count = FC_NETS };
    // Someone may have left in the middle, to solve the puzzle or to look for the code.
    for (int i = 0; i < FC_NETS; ++i) {
        struct fc_account a;
        fc_account(i, &a);
        if (a.link != FC_JOINING) continue;
        nets.selected = net = i;
        page = STEPS;
        step = FC_BUSY;
    }
}

void join_one(enum fc_net which)
{
    join_open();
    alone = true;
    if (page != STEPS) ask_number(which);
}

void join_solved(const char *answer)
{
    fc_answer(FC_SIGNAL, FC_HUMAN, answer);
    net = FC_SIGNAL;
    page = STEPS;
    step = FC_BUSY;
}

static bool numeric(enum fc_step s) { return s == FC_CODE || s == FC_LOCK_PIN; }
static bool has_field(enum fc_step s) { return s >= FC_CODE; }

// The service has gone on to another step, or what was typed isn't right.
static void follow(const struct fc_account *a)
{
    if (page != STEPS) return;
    if (a->link != FC_JOINING) {
        // Over, or it never began. The number stays for another try.
        if (a->link != FC_IN) ask_number(net);
        return;
    }
    if (step == a->step) return;
    step = a->step;
    *text = 0;
    if (!has_field(step)) return;
    ui_editor_open(&editor, text, sizeof text);
    editor.digits = numeric(step);
    editor.secret = step == FC_PASSWORD || step == FC_LOCK_PIN;
    if (step == FC_EMAIL || step == FC_PASSWORD) editor.mode = UI_LOWER;
}

static bool typed(void)
{
    if (page == NUMBER) return strlen(number) > 5;
    return step == FC_CODE ? strlen(text) > 3 : *text;
}

static enum join_did back(void)
{
    if (page == WHICH || (alone && page == NUMBER)) return JOIN_LEAVES;
    if (page == STEPS) {
        fc_join_stop(net);
        ask_number(net);
    } else page = WHICH;
    return JOIN_STAYS;
}

static enum join_did field_key(const struct fc_account *a, enum handset_key k, int64_t now)
{
    char *in = page == NUMBER ? number : text;
    if (page == NUMBER && k == HS_HOLD_0 && !strcmp(number, "0")) {
        *number = '+';
        return JOIN_STAYS;
    }
    if (k == HS_RIGHT_SOFT && !*in && page == STEPS && a->other && !a->wait) {
        fc_other_way(net);
        return JOIN_STAYS;
    }
    bool empty = !*in;
    enum ui_edit did = ui_editor_key(&editor, k, now);
    if (did == UI_EDIT_CANCEL || (empty && k == HS_BACK)) return back();
    if (did == UI_EDIT_DONE && typed()) {
        if (page == NUMBER) {
            fc_join(net, number);
            page = STEPS;
            step = FC_BUSY;
        } else fc_answer(net, step, text);
    }
    return did == UI_EDIT_IGNORED ? JOIN_IGNORES : JOIN_STAYS;
}

enum join_did join_key(enum handset_key k, int64_t now)
{
    struct fc_account a;
    fc_account(net, &a);
    follow(&a);
    if (a.link == FC_ABSENT) return k == HS_BACK || k == HS_LEFT ? JOIN_LEAVES : JOIN_IGNORES;
    if (page == NUMBER || (page == STEPS && has_field(step))) return field_key(&a, k, now);
    if (k == HS_BACK || k == HS_LEFT) return back();
    if (page == WHICH) {
        if (ui_list_key(&nets, k)) return JOIN_STAYS;
        if (k != HS_OK && k != HS_RIGHT) return JOIN_IGNORES;
        fc_account(nets.selected, &a);
        if (a.link == FC_IN) return JOIN_IGNORES;
        ask_number(nets.selected);
        return JOIN_STAYS;
    }
    if (k != HS_OK || step != FC_HUMAN) return JOIN_IGNORES;
    app_show("browser", FC_PUZZLE);
    return JOIN_STAYS;
}

// --- drawing ---

static const char *trouble(const struct fc_account *a)
{
    static const char *const texts[] = {
        [FC_ENDED] = N_("This phone was signed out. Sign in again to go on."),
        [FC_BANNED] = N_("This account is blocked. Only their support can help."),
        [FC_OUTDATED] = N_("This version is too old. Look for an update in Settings."),
        [FC_TOO_OFTEN] = N_("Too many tries. Wait a while before the next one."),
        [FC_NO_CODE] = N_("Telegram only sends codes to its own apps. Sign in to Telegram on another phone or computer first, then try again here."),
        [FC_NO_NETWORK] = N_("No connection. Check Wi-Fi or mobile data."),
        [FC_NOT_BUILT] = N_("This version of OpenFlip can't use it.")
    };
    if (a->trouble == FC_WRONG) return page == NUMBER ? T("This number doesn't work. Write it with its country code.") :
        step == FC_CODE ? T("That isn't the code. Try again.") : T("That isn't right. Try again.");
    return a->trouble ? T(texts[a->trouble]) : NULL;
}

static void net_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    struct fc_account a;
    fc_account(i, &a);
    out->icon = chat_net_icon(i);
    out->text = chat_net(i);
    out->detail = a.link == FC_IN ? calls_number(a.number) : NULL;
    out->mark = a.link == FC_IN ? UI_CHOSEN : UI_MORE;
}

static void draw_which(void)
{
    int w = UI_W - 2*UI_PAD, y = UI_TOP + 12;
    y = ui_para(UI_PAD, y, w, UI_LEFT, UI_BOLD, UI_INK, T("All your chats in one place")) + 6;
    y = ui_para(UI_PAD, y, w, UI_LEFT, UI_SMALL, UI_MUTED, T("Join with one of these, or with both.")) + 12;
    ui_list_draw_in(&nets, 2, y, UI_BOTTOM, net_row, NULL);
    ui_keys(NULL, "Join", NULL);
}

static void field(int y, const char *what, const struct fc_account *a, const char *help, const char *right)
{
    int w = UI_W - 2*UI_PAD, h = ui_height(UI_BODY) + 14;
    const char *wrong = trouble(a);
    y = ui_para(UI_PAD, y, w, UI_LEFT, UI_BODY, UI_INK, what) + 8;
    ui_editor_draw(&editor, y, h);
    y += h + 6;
    if (!editor.digits) {
        ui_editor_hint(&editor, y);
        y += ui_height(UI_SMALL) + 6;
    }
    if (wrong) y = ui_para(UI_PAD, y + 2, w, UI_LEFT, UI_SMALL, UI_ALERT, wrong) + 6;
    if (help) ui_para(UI_PAD, y + 2, w, UI_LEFT, UI_SMALL, UI_MUTED, help);
    ui_keys(NULL, typed() ? "Next" : NULL, *(page == NUMBER ? number : text) ? UI_ERASE : right);
}

static void draw_number(const struct fc_account *a)
{
    field(UI_TOP + 12, T("Your number"), a, trouble(a) ? NULL : net == FC_SIGNAL ?
          T("Signal is on one phone at a time. If another one has this number now, it stops there, and its chats stay behind.") :
          T("Your chats and groups come along. Hold 0 for a plus."), NULL);
}

static void draw_code(const struct fc_account *a)
{
    char help[240], left[80], again[24] = "";
    const char *to = calls_number(a->number);
    if (a->way == FC_BY_CALL) snprintf(help, sizeof help, T("A voice reads it to you. The call comes to %s."), to);
    else if (a->way == FC_BY_APP) COPY(help, T("It's in Telegram on your other phone or computer, in the chat with Telegram."));
    else if (a->way == FC_BY_EMAIL) snprintf(help, sizeof help, T("It went to %s."), a->hint);
    else snprintf(help, sizeof help, net == FC_SIGNAL ? T("It comes as a text to %s and fills itself in.") : T("It comes as a text to %s."), to);
    if (a->other && a->wait) {
        snprintf(left, sizeof left, a->other == FC_BY_CALL ? T("Or get a call in %d:%02d.") : T("Or another way in %d:%02d."), a->wait/60, a->wait % 60);
        size_t n = strlen(help);
        snprintf(help + n, sizeof help - n, "\n%s", left);
    } else if (a->other) COPY(again, a->other == FC_BY_CALL ? "Call me" : a->other == FC_BY_TEXT ? "Text me" : "Another way");
    field(UI_TOP + 12, T("The code"), a, help, *again ? again : NULL);
}

static void draw_step(const struct fc_account *a)
{
    char help[FC_HINT + 64];
    switch (step) {
    case FC_BUSY:
        ui_empty(chat_net_icon(net), "One moment", NULL);
        ui_keys(NULL, NULL, NULL);
        break;
    case FC_HUMAN:
        ui_empty(UI_ICON_PERSON, "Are you a person?", trouble(a) ? trouble(a) : T("Signal wants to be sure. A puzzle opens in the Browser. Solve it, and it leads back here."));
        ui_keys(NULL, "Open", NULL);
        break;
    case FC_CODE: draw_code(a); break;
    case FC_LOCK_PIN: field(UI_TOP + 12, T("Your Signal PIN"), a, T("It guards this number. You chose it when you joined Signal."), NULL); break;
    case FC_PASSWORD:
        if (*a->hint) snprintf(help, sizeof help, T("Your hint: %s"), a->hint);
        field(UI_TOP + 12, T("Your Telegram password"), a, *a->hint ? help : NULL, NULL);
        break;
    case FC_EMAIL: field(UI_TOP + 12, T("Your email address"), a, T("Telegram sends the codes there from now on."), NULL); break;
    case FC_FIRST_NAME: field(UI_TOP + 12, T("Your name"), a, T("The people you write to see it."), NULL); break;
    }
}

void join_draw(int64_t now)
{
    (void)now;
    struct fc_account a;
    fc_account(net, &a);
    follow(&a);
    ui_title(page == WHICH ? "FlipChat" : chat_net(net));
    if (a.link == FC_ABSENT) {
        ui_title("FlipChat");
        ui_empty(UI_ICON_FLIPCHAT, "FlipChat isn't running", T("Restart the phone if it stays like this."));
        ui_keys(NULL, NULL, NULL);
    } else if (page == WHICH) draw_which();
    else if (page == NUMBER) draw_number(&a);
    else draw_step(&a);
}

int64_t join_next(int64_t now)
{
    struct fc_account a;
    fc_account(net, &a);
    if (page == WHICH) return APP_IDLE;
    if (ui_editor_tick(&editor, now)) return now;
    int64_t letter = ui_editor_due(&editor), second = page == STEPS && a.wait ? now + ROW_MS : APP_IDLE;
    return letter && letter < second ? letter : second;
}
bool join_typing(void) { return page == NUMBER || (page == STEPS && has_field(step) && (editor.digits || ui_editor_holds(&editor))); }
