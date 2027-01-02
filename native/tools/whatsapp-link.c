// Joins this phone to the owner's account, as one of its linked devices.
#include "app.h"
#include "text.h"
#include "ui.h"
#include "whatsapp.h"
#include "lang.h"
#include <stdio.h>
#include <string.h>

static enum { WELCOME, NUMBER, CODE } step;
static struct ui_editor editor;
static char number[WA_NUMBER];

void link_open(void)
{
    step = WELCOME;
    *number = 0;
}

enum link_step link_key(enum handset_key k, int64_t now)
{
    struct wa_status s;
    wa_status(&s);
    if (step == NUMBER) {
        if (k == HS_HOLD_0 && !strcmp(number, "0")) {
            *number = '+';
            return LINK_STAYS;
        }
        bool empty = !*number;
        enum ui_edit did = ui_editor_key(&editor, k, now);
        if (did == UI_EDIT_CANCEL || (empty && k == HS_BACK)) step = WELCOME;
        else if (did == UI_EDIT_DONE && strlen(number) > 5) {
            wa_link(number);
            step = CODE;
        }
        return did == UI_EDIT_IGNORED ? LINK_IGNORES : LINK_STAYS;
    }
    if (k == HS_BACK || k == HS_LEFT) {
        if (step == WELCOME) return LINK_LEAVES;
        wa_link_stop();
        step = WELCOME;
    } else if (s.link == WA_ABSENT) return LINK_IGNORES;
    else if (k == HS_OK && step == WELCOME) {
        wa_link(NULL);
        step = CODE;
    } else if (k == HS_RIGHT_SOFT) {
        if (step == CODE) wa_link_stop();
        ui_editor_open(&editor, number, sizeof number);
        editor.digits = true;
        step = NUMBER;
    } else return LINK_IGNORES;
    return LINK_STAYS;
}

static const char *trouble(enum wa_trouble is)
{
    static const char *const texts[] = {
        [WA_LOGGED_OUT] = N_("This phone was taken off the list of linked devices."),
        [WA_BANNED] = N_("WhatsApp has blocked this account. Ask for a review on your other phone."),
        [WA_PASSKEY] = N_("Your account asks for a passkey. This phone can't give one. Remove it on your other phone, in Settings, Account, Passkeys."),
        [WA_OUTDATED] = N_("WhatsApp wants a newer version of this tool. Look for an update in Settings."),
        [WA_NO_LINK] = N_("It took too long, or the other phone said no."),
        [WA_NO_ROOM] = N_("The phone's storage is full.")
    };
    return is == WA_FINE ? NULL : T(texts[is]);
}

static void draw_welcome(const struct wa_status *s)
{
    int w = UI_W - 2*UI_PAD, y = UI_TOP + 10;
    const char *why = trouble(s->trouble);
    ui_icon(UI_PAD, y, UI_M, UI_ICON_WHATSAPP, UI_ACCENT);
    y = ui_para(UI_PAD + 34, y + 2, w - 34, UI_LEFT, UI_BOLD, UI_INK, T("Link to your account")) + 12;
    if (why) y = ui_para(UI_PAD, y, w, UI_LEFT, UI_SMALL, UI_ALERT, why);
    else {
        y = ui_para(UI_PAD, y, w, UI_LEFT, UI_SMALL, UI_INK,
                    T("You need the phone that has WhatsApp now. It stays the main one, so turn it on at least every two weeks.")) + 10;
        y = ui_para(UI_PAD, y, w, UI_LEFT, UI_SMALL, UI_INK,
                    T("This tool isn't made by WhatsApp. They don't allow others, and may block an account that uses one."));
    }
    ui_keys(NULL, why ? "Try again" : "Link", "By number");
}

static void draw_number(void)
{
    int y = UI_TOP + 10, w = UI_W - 2*UI_PAD, h = ui_height(UI_BODY) + 14;
    y = ui_para(UI_PAD, y, w, UI_LEFT, UI_BODY, UI_INK, T("Your WhatsApp number")) + 8;
    ui_editor_draw(&editor, y, h);
    ui_para(UI_PAD, y + h + 10, w, UI_LEFT, UI_SMALL, UI_MUTED,
            T("Hold 0 for a plus, if it is from another country. Your other phone then asks for eight letters, which show here."));
    ui_keys(NULL, strlen(number) > 5 ? "Next" : NULL, UI_ERASE);
}

static void draw_code(const struct wa_status *s)
{
    enum { SIZE = 214 };
    int w = UI_W - 2*UI_PAD;
    if (*s->code) {
        ui_qr((UI_W - SIZE)/2, UI_TOP + 1, SIZE, s->code);
        ui_para(UI_PAD, UI_TOP + SIZE + 3, w, UI_CENTRE, UI_SMALL, UI_INK, T("On your other phone: Settings, Linked devices"));
        ui_keys(NULL, NULL, "By number");
    } else if (*s->typed) {
        char shown[sizeof s->typed + 4];
        snprintf(shown, sizeof shown, "%.4s - %s", s->typed, strlen(s->typed) > 4 ? s->typed + 4 : "");
        int y = ui_para(UI_PAD, UI_TOP + 10, w, UI_LEFT, UI_SMALL, UI_INK,
                        T("On your other phone: Settings, Linked devices, Link a device, Link with phone number instead. Then type this:")) + 16;
        ui_box(UI_PAD, y, w, ui_height(UI_BOLD) + 24, UI_ACCENT);
        y = ui_text(UI_PAD, y + 12, w, UI_CENTRE, UI_BOLD, UI_INK, shown) + 24;
        ui_para(UI_PAD, y, w, UI_LEFT, UI_SMALL, UI_MUTED, T("This page goes on by itself."));
        ui_keys(NULL, NULL, NULL);
    } else {
        ui_empty(UI_ICON_WHATSAPP, "Asking for a code", NULL);
        ui_keys(NULL, NULL, NULL);
    }
}

void link_draw(int64_t now)
{
    (void)now;
    struct wa_status s;
    wa_status(&s);
    if (step == CODE && s.link == WA_UNLINKED) step = WELCOME;
    ui_title("WhatsApp");
    if (s.link == WA_ABSENT) {
        ui_empty(UI_ICON_WHATSAPP, "WhatsApp isn't running", T("Restart the phone if it stays like this."));
        ui_keys(NULL, NULL, NULL);
    } else if (step == WELCOME) draw_welcome(&s);
    else if (step == NUMBER) draw_number();
    else draw_code(&s);
}

int64_t link_next(int64_t now) { (void)now; return APP_IDLE; }
bool link_typing(void) { return step == NUMBER; }
