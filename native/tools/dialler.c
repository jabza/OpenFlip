// The Phone tool, and the emergency dialler that the lock screen opens.
#include "dialler.h"
#include "big.h"
#include "calls.h"
#include "contacts.h"
#include "lang.h"
#include "phone/phone.h"
#include "text.h"
#include <string.h>

enum { NUMBER_Y = 38, STATE_Y = 68, MATCHES_Y = 92, MATCHES = 3 };
static char number[PHONE_NUMBER];
static struct contact matches[MATCHES];
static int found, chosen; // 0 is the number itself, then the matches

// True if the key changed the number.
static bool type(char number[PHONE_NUMBER], enum handset_key key)
{
    size_t n = strlen(number);
    char c = key >= HS_DIGIT_0 && key <= HS_DIGIT_9 ? (char)('0' + key - HS_DIGIT_0) :
             key == HS_STAR ? '*' : key == HS_HASH ? '#' : key == HS_HOLD_0 ? '+' : 0;
    if (c == '+' && n && number[n - 1] == '0') --n; // The press wrote it
    if (key == HS_BACK && n) number[n - 1] = 0;
    else if (c && n < PHONE_NUMBER - 1) {
        number[n] = c;
        number[n + 1] = 0;
    } else return false;
    return true;
}

// The end matters while typing, so a long one loses its start.
static void draw_number(int y, const char *number)
{
    big_text(true);
    while (ui_width(UI_BOLD, number) > UI_W - 2*UI_PAD) ++number;
    big_text(false);
    big_para(y, UI_INK, number);
}

static void search(void)
{
    found = *number ? phone_contacts(number, 0, matches, MATCHES) : 0;
    if (chosen > found) chosen = found;
}

// Codes and emergency services don't get messages.
static const char *writes_to(void)
{
    if (chosen) return matches[chosen - 1].number;
    return number[strspn(number, "+0123456789")] || phone_emergency(number) ? "" : number;
}

static void open(int64_t now)
{
    (void)now;
    *number = 0;
    chosen = 0;
}

static enum app_action key(enum handset_key k, int64_t now)
{
    search();
    if (type(number, k)) chosen = 0;
    else if (k == HS_BACK) return APP_BACK;
    else if ((k == HS_CALL || k == HS_LEFT_SOFT) && !*number) app_show("recents", "");
    else if (k == HS_RIGHT_SOFT && !*number) app_show("contacts", "");
    else if (!*number) return APP_IGNORED;
    else if (k == HS_OK || k == HS_CALL) return calls_dial(chosen ? matches[chosen - 1].number : number, now) ? APP_BACK : APP_DRAW;
    else if (k == HS_LEFT_SOFT && *writes_to()) app_show("messages", writes_to());
    else if (k == HS_RIGHT_SOFT && chosen) app_show("contacts", matches[chosen - 1].number);
    else if (k == HS_RIGHT_SOFT) contacts_add(number);
    else if (k == HS_DOWN || k == HS_UP) chosen = (chosen + (k == HS_DOWN ? 1 : found)) % (found + 1);
    else return APP_IGNORED;
    return APP_DRAW;
}

static void row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    *out = (struct ui_row){ .icon = UI_ICON_PERSON, .text = matches[i].name, .detail = matches[i].number };
}

// The kit's list always has a selection. Until Down is pressed the number is
// what the centre key calls, so show the same rows without one.
static void draw_quiet(void)
{
    int body = ui_height(UI_BODY), small = ui_height(UI_SMALL), step = setting(SET_large_text) ? 65 : 52;
    for (int i = 0; i < found; ++i) {
        int y = MATCHES_Y + i*step, top = y + (step - body - small - 2)/2;
        ui_icon(UI_PAD, y + (step - 24)/2, UI_M, UI_ICON_PERSON, UI_INK);
        ui_text(UI_PAD + 34, top, UI_W - 2*UI_PAD - 34, UI_LEFT, UI_BODY, UI_INK, matches[i].name);
        ui_text(UI_PAD + 34, top + body + 2, UI_W - 2*UI_PAD - 34, UI_LEFT, UI_SMALL, UI_MUTED, matches[i].number);
    }
}

static void draw(int64_t now)
{
    (void)now;
    const struct call_trouble *trouble = calls_trouble();
    search();
    if (!*number) {
        ui_empty(UI_ICON_PHONE, trouble ? trouble->what : "Type a number or a name",
                 trouble ? T("Emergency calls work.") : NULL);
        ui_keys("Recents", NULL, "Contacts");
        return;
    }
    bool emergency = phone_emergency(number);
    draw_number(NUMBER_Y, number);
    ui_text(0, STATE_Y, UI_W, UI_CENTRE, UI_SMALL, UI_MUTED,
            emergency ? T("Emergency number") : !strcmp(number, "*#06#") ? T("No IMEI available here") : trouble ? T(trouble->what) : NULL);
    if (chosen) {
        struct ui_list list = { .count = found, .selected = chosen - 1 };
        ui_list_draw_in(&list, 2, MATCHES_Y, UI_BOTTOM, row, NULL);
    } else draw_quiet();
    ui_keys(*writes_to() ? "Message" : NULL, "Call", chosen ? "Contact" : "Save|contact");
}

static bool typing(void) { return true; } // 0 held is +

const struct app phone_app = { .name = N_("Phone"), .open = open, .key = key, .draw = draw, .typing = typing };

// --- On a locked phone -------------------------------------------------------

static char urgent[PHONE_NUMBER];
static bool refused;

void emergency_open(void)
{
    *urgent = 0;
    refused = false;
}

enum app_action emergency_key(enum handset_key k, int64_t now)
{
    bool was = refused;
    refused = false;
    if (type(urgent, k == HS_RIGHT_SOFT ? HS_BACK : k)) return APP_DRAW;
    if (k == HS_LEFT_SOFT || k == HS_BACK || k == HS_END || k == HS_POWER) return APP_BACK;
    if ((k != HS_CALL && k != HS_OK) || !*urgent) return was ? APP_DRAW : APP_IGNORED;
    refused = !phone_emergency(urgent);
    return !refused && calls_dial(urgent, now) ? APP_BACK : APP_DRAW;
}

void emergency_draw(void)
{
    ui_icon((UI_W - 36)/2, 52, UI_L, UI_ICON_PHONE, UI_ALERT);
    ui_text(0, 102, UI_W, UI_CENTRE, UI_BOLD, UI_INK, T("Emergency call"));
    draw_number(140, urgent);
    ui_para(2*UI_PAD, 180, UI_W - 4*UI_PAD, UI_CENTRE, UI_SMALL, refused ? UI_ALERT : UI_MUTED,
            refused ? T("This isn't an emergency number.") : T("Type 112, 911 or 999, then press Call."));
    ui_keys("Back", *urgent ? "Call" : NULL, *urgent ? "Delete" : NULL);
}
