#include "sim.h"
#include "big.h"
#include "lang.h"
#include "phone/phone.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>

enum { PIN_MIN = 4, PIN_MAX = 8, PUK_SIZE = 8 };
static enum { OPEN, NEEDS_PIN, NEEDS_PUK } need;
static enum { CODE, NEW_PIN, NEW_AGAIN } step;
static char code[PUK_SIZE + 1], puk[PUK_SIZE + 1], pin[PIN_MAX + 1]; // code is the one being typed
static bool checking;         // One attempt is on its way to the SIM
static bool wanted, skipped;
static const char *wrong;
static int tries;

static void forget(void)
{
    memset(code, 0, sizeof code);
    memset(puk, 0, sizeof puk);
    memset(pin, 0, sizeof pin);
    step = CODE;
    checking = false;
}

bool sim_tick(void)
{
    struct phone_status s;
    phone_status(&s);
    int now = !s.radio ? OPEN : s.sim == PHONE_SIM_LOCKED ? NEEDS_PIN : s.sim == PHONE_SIM_BLOCKED ? NEEDS_PUK : OPEN;
    bool changed = now != (int)need || s.tries != tries;
    if (now != (int)need) {
        forget();
        wrong = NULL;
        if (now == OPEN) wanted = false;
        if (s.sim == PHONE_SIM_READY) skipped = false;
        need = now;
    } else if (checking && s.tries < tries) {
        forget();
        wrong = need == NEEDS_PUK ? N_("Wrong PUK.") : N_("Wrong PIN.");
    }
    tries = s.tries;
    return changed;
}

bool sim_locked(void) { return need != OPEN; }
bool sim_open(bool home) { return need != OPEN && (wanted || (home && !skipped)); }
void sim_ask(void) { wanted = need != OPEN; }

static bool typing_puk(void) { return need == NEEDS_PUK && step == CODE; }
static int shortest(void) { return typing_puk() ? PUK_SIZE : PIN_MIN; }

// Every attempt comes from one press of OK and is never repeated here.
static void confirm(void)
{
    wrong = NULL;
    if (need == NEEDS_PIN) {
        checking = true;
        phone_unlock(code);
    } else if (step == CODE) {
        strcpy(puk, code);
        step = NEW_PIN;
    } else if (step == NEW_PIN) {
        strcpy(pin, code);
        step = NEW_AGAIN;
    } else if (strcmp(pin, code)) {
        wrong = N_("Those were different. Start again.");
        step = NEW_PIN;
    } else {
        checking = true;
        phone_unblock(puk, pin);
    }
    memset(code, 0, sizeof code);
}

bool sim_key(enum handset_key key)
{
    int n = (int)strlen(code);
    if (key == HS_LEFT_SOFT || key == HS_END || key == HS_POWER) {
        forget();
        wrong = NULL;
        wanted = false;
        skipped = true;
    } else if (key >= HS_DIGIT_0 && key <= HS_DIGIT_9 && n < PIN_MAX) {
        // Also starts over if the SIM never said whether the last one was right.
        if (checking) forget();
        wrong = NULL;
        code[n] = (char)('0' + key - HS_DIGIT_0);
    } else if ((key == HS_BACK || key == HS_RIGHT_SOFT) && n) code[n - 1] = 0;
    else if (key == HS_OK && n >= shortest()) confirm();
    else return false;
    return true;
}

static const char *title(void)
{
    return checking ? T("Checking") : step == NEW_PIN ? T("New SIM PIN") : step == NEW_AGAIN ? T("New SIM PIN again") :
           typing_puk() ? T("SIM blocked") : T("SIM PIN");
}

static void attempts(char *out, size_t size)
{
    bool blocked = need == NEEDS_PUK;
    if (tries == 1) snprintf(out, size, "%s", blocked ? T("Last try, then the SIM is lost.") : T("Last try, then the SIM asks for its PUK."));
    else if (tries > 1) snprintf(out, size, blocked ? T("%d tries left, then the SIM is lost.") : T("%d tries left."), tries);
    else *out = 0;
}

static void explain(char *out, size_t size)
{
    char left[96];
    attempts(left, sizeof left);
    if (checking) *out = 0;
    else if (step != CODE) snprintf(out, size, "%s", wrong ? T(wrong) : T("4 to 8 digits"));
    else snprintf(out, size, "%s%s%s%s", wrong ? T(wrong) : "", wrong ? " " : "",
                  need == NEEDS_PUK ? T("Enter the PUK from your provider. ") : "", left);
}

void sim_draw(void)
{
    char text[240];
    int n = (int)strlen(code);
    ui_icon((UI_W - 36)/2, 52, UI_L, UI_ICON_SIM, UI_ACCENT);
    ui_text(0, 102, UI_W, UI_CENTRE, UI_BOLD, UI_INK, title());
    // The PUK is copied from a card, so it can be read back. A PIN can't.
    if (typing_puk()) big_para(136, UI_ACCENT, n ? code : "--------");
    else if (!checking) ui_dots(140, n, n > PIN_MIN ? n : PIN_MIN);
    explain(text, sizeof text);
    ui_para(2*UI_PAD, 176, UI_W - 4*UI_PAD, UI_CENTRE, UI_SMALL, wrong || tries == 1 ? UI_ALERT : UI_MUTED, text);
    ui_keys("Skip", n >= shortest() ? "OK" : NULL, n ? UI_ERASE : NULL);
}
