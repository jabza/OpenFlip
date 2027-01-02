// Joining Signal or Telegram on this phone. What is asked for next comes from the
// service, since each network has its own way.
#include "app.h"
#include "calls.h"
#include "lang.h"
#include "messages.h"
#include "notices.h"
#include "text.h"
#include "ui.h"
#include "web/app.h"
#include <stdio.h>
#include <string.h>

enum { ROW_MS = 1000 };
static enum { WHICH, NUMBER, STEPS, PUZZLE } page; // PUZZLE: in an account that's in use
static enum talk_net net;
static bool alone;               // Only this network is asked about, and Back leaves
static enum talk_step step;        // The one that the field is for
static struct ui_list nets;
static struct ui_editor editor;
static char number[TALK_NUMBER], text[TALK_HINT];

const char *chat_net(enum talk_net which)
{
    return which == TALK_SIGNAL ? "Signal" : which == TALK_TELEGRAM ? "Telegram" : T("Text message");
}
enum ui_icon chat_net_icon(enum talk_net which)
{
    return which == TALK_SIGNAL ? UI_ICON_ON_SIGNAL : which == TALK_TELEGRAM ? UI_ICON_ON_TELEGRAM : UI_ICON_ON_SMS;
}

static void ask_number(enum talk_net which)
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
    nets = (struct ui_list){ .count = TALK_NETS };
    // Someone may have left in the middle, to solve the puzzle or to look for the code.
    for (int i = 0; i < TALK_NETS; ++i) {
        struct talk_account a;
        talk_account(i, &a);
        if (a.link != TALK_JOINING) continue;
        nets.selected = net = i;
        page = STEPS;
        step = TALK_BUSY;
    }
}

void join_one(enum talk_net which)
{
    join_open();
    alone = true;
    if (page != STEPS) ask_number(which);
}

bool join_asks(void)
{
    struct talk_account a;
    talk_account(TALK_SIGNAL, &a);
    return a.link == TALK_IN && a.step == TALK_HUMAN;
}
void join_puzzle(void) { page = PUZZLE; net = TALK_SIGNAL; }
bool join_puzzling(void) { return page == PUZZLE; }

// The Browser has the answer to the puzzle.
static void solved(const char *answer)
{
    talk_answer(TALK_SIGNAL, TALK_HUMAN, answer);
    notice_clear("asks");
    net = TALK_SIGNAL;
    page = STEPS;
    step = TALK_BUSY;
    app_go(&messages_app);
}

bool join_done(void)
{
    struct talk_account a;
    talk_account(net, &a);
    return page == PUZZLE ? !join_asks() : page == STEPS && a.link == TALK_IN;
}

static bool numeric(enum talk_step s) { return s == TALK_CODE || s == TALK_LOCK_PIN; }
static bool has_field(enum talk_step s) { return s >= TALK_CODE; }

// The service has gone on to another step, or what was typed isn't right.
static void follow(const struct talk_account *a)
{
    if (page != STEPS) return;
    if (a->link != TALK_JOINING) {
        // Over, or it never began. The number stays for another try.
        if (a->link != TALK_IN) ask_number(net);
        return;
    }
    if (step == a->step) return;
    step = a->step;
    *text = 0;
    if (!has_field(step)) return;
    ui_editor_open(&editor, text, sizeof text);
    editor.digits = numeric(step);
    editor.secret = step == TALK_PASSWORD || step == TALK_LOCK_PIN;
    if (step == TALK_EMAIL || step == TALK_PASSWORD) editor.mode = UI_LOWER;
}

static bool typed(void)
{
    if (page == NUMBER) return strlen(number) > 5;
    return step == TALK_CODE ? strlen(text) > 3 : *text;
}

static enum join_did back(void)
{
    if (page == WHICH || page == PUZZLE || (alone && page == NUMBER)) return JOIN_LEAVES;
    if (page == STEPS) {
        talk_join_stop(net);
        ask_number(net);
    } else page = WHICH;
    return JOIN_STAYS;
}

static enum join_did field_key(const struct talk_account *a, enum handset_key k, int64_t now)
{
    char *in = page == NUMBER ? number : text;
    if (page == NUMBER && k == HS_HOLD_0 && !strcmp(number, "0")) {
        *number = '+';
        return JOIN_STAYS;
    }
    if (k == HS_RIGHT_SOFT && !*in && page == STEPS && a->other && !a->wait) {
        talk_other_way(net);
        return JOIN_STAYS;
    }
    bool empty = !*in;
    enum ui_edit did = ui_editor_key(&editor, k, now);
    if (did == UI_EDIT_CANCEL || (empty && k == HS_BACK)) return back();
    if (did == UI_EDIT_DONE && typed()) {
        if (page == NUMBER) {
            talk_join(net, number);
            page = STEPS;
            step = TALK_BUSY;
        } else talk_answer(net, step, text);
    }
    return did == UI_EDIT_IGNORED ? JOIN_IGNORES : JOIN_STAYS;
}

enum join_did join_key(enum handset_key k, int64_t now)
{
    struct talk_account a;
    talk_account(net, &a);
    follow(&a);
    if (a.link == TALK_ABSENT) return k == HS_BACK || k == HS_LEFT ? JOIN_LEAVES : JOIN_IGNORES;
    if (page == NUMBER || (page == STEPS && has_field(step))) return field_key(&a, k, now);
    if (k == HS_BACK || k == HS_LEFT) return back();
    if (page == WHICH) {
        if (ui_list_key(&nets, k)) return JOIN_STAYS;
        if (k != HS_OK && k != HS_RIGHT) return JOIN_IGNORES;
        talk_account(nets.selected, &a);
        if (a.link == TALK_IN) return JOIN_IGNORES;
        ask_number(nets.selected);
        return JOIN_STAYS;
    }
    if (k != HS_OK || (page == STEPS && step != TALK_HUMAN)) return JOIN_IGNORES;
    web_app_visit(page == PUZZLE ? TALK_PUZZLE_AGAIN : TALK_PUZZLE, solved);
    return JOIN_STAYS;
}

// --- drawing ---

static const char *trouble(const struct talk_account *a)
{
    static const char *const texts[] = {
        [TALK_ENDED] = N_("This phone was signed out. Sign in again to go on."),
        [TALK_BANNED] = N_("This account is blocked. Only their support can help."),
        [TALK_OUTDATED] = N_("This version is too old. Look for an update in Settings."),
        [TALK_TOO_OFTEN] = N_("Too many tries. Wait a while before the next one."),
        [TALK_NO_CODE] = N_("Telegram only sends codes to its own apps. Sign in to Telegram on another phone or computer first, then try again here."),
        [TALK_NO_NETWORK] = N_("No connection. Check Wi-Fi or mobile data."),
        [TALK_NOT_BUILT] = N_("This version of OpenFlip can't use it.")
    };
    if (a->trouble == TALK_WRONG) return page == NUMBER ? T("This number doesn't work. Write it with its country code.") :
        step == TALK_CODE ? T("That isn't the code. Try again.") : T("That isn't right. Try again.");
    return a->trouble ? T(texts[a->trouble]) : NULL;
}

static void net_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    struct talk_account a;
    talk_account(i, &a);
    out->icon = chat_net_icon(i);
    out->text = chat_net(i);
    out->detail = a.link == TALK_IN ? calls_number(a.number) : NULL;
    out->mark = a.link == TALK_IN ? UI_CHOSEN : UI_MORE;
}

static void draw_which(void)
{
    int w = UI_W - 2*UI_PAD, y = UI_TOP + 12;
    y = ui_para(UI_PAD, y, w, UI_LEFT, UI_BOLD, UI_INK, T("All your chats in one place")) + 6;
    y = ui_para(UI_PAD, y, w, UI_LEFT, UI_SMALL, UI_MUTED, T("Join with one of these, or with both.")) + 12;
    ui_list_draw_in(&nets, 2, y, UI_BOTTOM, net_row, NULL);
    ui_keys(NULL, "Join|account", NULL);
}

static void field(int y, const char *what, const struct talk_account *a, const char *help, const char *right)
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
    ui_keys(NULL, typed() ? "Next" : NULL, *(page == NUMBER ? number : text) ? "Delete" : right);
}

static void draw_number(const struct talk_account *a)
{
    field(UI_TOP + 12, T("Your number"), a, trouble(a) ? NULL : net == TALK_SIGNAL ?
          T("Signal is on one phone at a time. If another one has this number now, it stops there, and its chats stay behind.") :
          T("Your chats and groups come along. Hold 0 for a plus."), NULL);
}

static void draw_code(const struct talk_account *a)
{
    char help[240], left[80], again[24] = "";
    const char *to = calls_number(a->number);
    if (a->way == TALK_BY_CALL) snprintf(help, sizeof help, T("A voice reads it to you. The call comes to %s."), to);
    else if (a->way == TALK_BY_APP) COPY(help, T("It's in Telegram on your other phone or computer, in the chat with Telegram."));
    else if (a->way == TALK_BY_EMAIL) snprintf(help, sizeof help, T("It went to %s."), a->hint);
    else snprintf(help, sizeof help, net == TALK_SIGNAL ? T("It comes as a text to %s and fills itself in.") : T("It comes as a text to %s."), to);
    if (a->other && a->wait) {
        snprintf(left, sizeof left, a->other == TALK_BY_CALL ? T("Or get a call in %d:%02d.") : T("Or another way in %d:%02d."), a->wait/60, a->wait % 60);
        size_t n = strlen(help);
        snprintf(help + n, sizeof help - n, "\n%s", left);
    } else if (a->other) COPY(again, a->other == TALK_BY_CALL ? "Call me" : a->other == TALK_BY_TEXT ? "Text me" : "Another way");
    field(UI_TOP + 12, T("The code"), a, help, *again ? again : NULL);
}

static void draw_puzzle(const struct talk_account *a)
{
    ui_empty(UI_ICON_PERSON, "Are you a person?", trouble(a) ? trouble(a) : page == PUZZLE ?
             T("Signal wants to be sure before your message goes out. A puzzle opens in the Browser. Solve it, and it leads back here.") :
             T("Signal wants to be sure. A puzzle opens in the Browser. Solve it, and it leads back here."));
    ui_keys(NULL, "Open", NULL);
}

static void draw_step(const struct talk_account *a)
{
    char help[TALK_HINT + 64];
    switch (step) {
    case TALK_BUSY:
        ui_empty(chat_net_icon(net), "One moment", NULL);
        ui_keys(NULL, NULL, NULL);
        break;
    case TALK_HUMAN: draw_puzzle(a); break;
    case TALK_CODE: draw_code(a); break;
    case TALK_LOCK_PIN: field(UI_TOP + 12, T("Your Signal PIN"), a, T("It guards this number. You chose it when you joined Signal."), NULL); break;
    case TALK_PASSWORD:
        if (*a->hint) snprintf(help, sizeof help, T("Your hint: %s"), a->hint);
        field(UI_TOP + 12, T("Your Telegram password"), a, *a->hint ? help : NULL, NULL);
        break;
    case TALK_EMAIL: field(UI_TOP + 12, T("Your email address"), a, T("Telegram sends the codes there from now on."), NULL); break;
    case TALK_FIRST_NAME: field(UI_TOP + 12, T("Your name"), a, T("The people you write to see it."), NULL); break;
    }
}

void join_draw(int64_t now)
{
    (void)now;
    struct talk_account a;
    talk_account(net, &a);
    follow(&a);
    ui_title(page == WHICH ? T("Messages") : chat_net(net));
    if (a.link == TALK_ABSENT) {
        ui_empty(UI_ICON_MESSAGES, "Only texts work now", T("Restart the phone if Signal and Telegram stay away."));
        ui_keys(NULL, NULL, NULL);
    } else if (page == WHICH) draw_which();
    else if (page == NUMBER) draw_number(&a);
    else if (page == PUZZLE) draw_puzzle(&a);
    else draw_step(&a);
}

int64_t join_next(int64_t now)
{
    struct talk_account a;
    talk_account(net, &a);
    if (page == WHICH) return APP_IDLE;
    if (ui_editor_tick(&editor, now)) return now;
    int64_t letter = ui_editor_due(&editor), second = page == STEPS && a.wait ? now + ROW_MS : APP_IDLE;
    return letter && letter < second ? letter : second;
}
bool join_typing(void) { return page == NUMBER || (page == STEPS && has_field(step) && (editor.digits || ui_editor_holds(&editor))); }
