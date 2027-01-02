// Setting Spotify up, signing in again and disconnecting. The keys are typed on a
// computer or another phone: this screen says where, and how far it is.
#include "lang.h"
#include "settings.h"
#include "spotify-tool.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
static enum { CLOSED, WELCOME, GOING, ACCOUNT, SURE } page;
static struct ui_list rows;

static bool is_back(enum handset_key k) { return k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT; }

static void go(int where)
{
    spotify_setup_open(where == GOING);
    page = where;
}

void spotify_setup_start(void) { go(spotify_account() == SPOTIFY_READY ? CLOSED : WELCOME); }
void spotify_setup_stop(void) { if (page != CLOSED) go(CLOSED); }
void spotify_setup_account(void)
{
    rows = (struct ui_list){ .count = 1 };
    page = ACCOUNT;
}

bool spotify_setup_shown(void)
{
    enum spotify_account now = spotify_account();
    if (now == SPOTIFY_READY && (page == WELCOME || page == GOING)) go(CLOSED);
    if (now != SPOTIFY_READY && page == CLOSED) page = WELCOME;
    return page != CLOSED;
}

enum app_action spotify_setup_key(enum handset_key k)
{
    switch (page) {
    case WELCOME:
        if (is_back(k)) return APP_BACK;
        if (k != HS_OK || spotify_account() == SPOTIFY_UNKNOWN) return APP_IGNORED;
        go(GOING);
        return APP_DRAW;
    case GOING:
        if (!is_back(k)) return APP_IGNORED;
        go(WELCOME);
        return APP_DRAW;
    case ACCOUNT:
        if (is_back(k)) go(CLOSED);
        else if (ui_list_key(&rows, k)) {}
        else if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
        else page = SURE;
        return APP_DRAW;
    case SURE:
        if (k == HS_OK) {
            spotify_forget();
            go(WELCOME);
        } else if (is_back(k)) page = ACCOUNT;
        else return APP_IGNORED;
        return APP_DRAW;
    case CLOSED: break;
    }
    return APP_IGNORED;
}

const char *spotify_trouble_title(enum spotify_trouble trouble)
{
    static const char *const titles[] = {
        [SPOTIFY_FINE] = "", [SPOTIFY_OFFLINE] = N_("No connection"), [SPOTIFY_BUSY] = N_("Spotify asks for a break"),
        [SPOTIFY_REFUSED] = N_("Spotify had a problem"), [SPOTIFY_NO_PREMIUM] = N_("This needs Spotify Premium"),
        [SPOTIFY_OLD] = N_("The player is too old"), [SPOTIFY_SILENT] = N_("The player doesn't start"), [SPOTIFY_FULL] = N_("The phone is full")
    };
    return titles[trouble];
}
const char *spotify_trouble_detail(enum spotify_trouble trouble)
{
    static const char *const details[] = {
        [SPOTIFY_FINE] = NULL, [SPOTIFY_OFFLINE] = N_("Check Wi-Fi or mobile data."), [SPOTIFY_BUSY] = N_("Try again in some minutes."),
        [SPOTIFY_REFUSED] = N_("Try again later."), [SPOTIFY_NO_PREMIUM] = N_("The account that is signed in doesn't have it."),
        [SPOTIFY_OLD] = N_("It gets a new one from Spotify as soon as there's Wi-Fi."), [SPOTIFY_SILENT] = N_("Restart the phone and try again."),
        [SPOTIFY_FULL] = N_("It needs 60 MB for the player.")
    };
    return details[trouble] ? T(details[trouble]) : NULL;
}

// --- pictures ---

static void draw_welcome(void)
{
    enum spotify_account now = spotify_account();
    enum spotify_trouble trouble = spotify_trouble();
    if (now == SPOTIFY_UNKNOWN && trouble) ui_empty(UI_ICON_WARNING, spotify_trouble_title(trouble), spotify_trouble_detail(trouble));
    else if (now == SPOTIFY_UNKNOWN) ui_empty(UI_ICON_SPOTIFY, "Starting", NULL);
    else if (now == SPOTIFY_SIGN_IN) ui_empty(UI_ICON_KEY, "Sign in again", T("Spotify asks for it every six months. You need a computer or another phone on the same Wi-Fi."));
    else ui_empty(UI_ICON_SPOTIFY, "Set up Spotify", T("You need Spotify Premium, and a computer or another phone on the same Wi-Fi. It takes about ten minutes, once."));
    ui_keys("Back", now == SPOTIFY_UNKNOWN ? NULL : "Start", NULL);
}

static void draw_address(const struct spotify_setup *s)
{
    char url[64], code[32];
    int x = UI_PAD, w = UI_W - 2*UI_PAD, y = UI_TOP + 8, size = setting(SET_large_text) ? 104 : 120;
    snprintf(url, sizeof url, "http://%s/%s", s->address, s->code);
    snprintf(code, sizeof code, "%s %.3s %s", T("Code"), s->code, s->code + 3);
    ui_qr((UI_W - size) / 2, y, size, url);
    y = ui_para(x, y + size + 8, w, UI_CENTRE, UI_SMALL, UI_MUTED, T("Scan this with another phone on this Wi-Fi, or open it on a computer"));
    y = ui_text(x, y + 6, w, UI_CENTRE, UI_BOLD, UI_INK, s->address);
    ui_text(x, y + 4, w, UI_CENTRE, UI_BOLD, UI_ACCENT, code);
}

static const char *const steps[SPOTIFY_STEPS] = { N_("Player key"), N_("Client ID"), N_("Permission"), N_("Choose this phone") };
static void step_row(int i, struct ui_row *out, void *ctx)
{
    const struct spotify_setup *s = ctx;
    out->text = T(steps[i]);
    out->mark = s->done[i] ? UI_CHOSEN : UI_NO_MARK;
    out->dim = s->done[i];
}

static void draw_steps(struct spotify_setup *s)
{
    struct ui_list list = { .count = SPOTIFY_STEPS, .selected = 0 };
    while (list.selected < SPOTIFY_STEPS && s->done[list.selected]) ++list.selected;
    int step = list.selected, x = UI_PAD, w = UI_W - 2*UI_PAD, y = UI_TOP + SPOTIFY_STEPS * (setting(SET_large_text) ? 43 : 37);
    if (step == SPOTIFY_STEPS) list.selected = -1;
    ui_list_draw_in(&list, 1, UI_TOP, y, step_row, s);
    char text[200];
    if (s->trouble) snprintf(text, sizeof text, "%s", T(spotify_trouble_title(s->trouble)));
    else if (step < SPOTIFY_CHOOSE) snprintf(text, sizeof text, "%s", T("Follow the steps in the browser there."));
    else if (s->percent >= 0) snprintf(text, sizeof text, "%s", T("Getting the player from Spotify"));
    else if (step == SPOTIFY_CHOOSE) snprintf(text, sizeof text, T("Play a song in Spotify there, tap its sign for devices and choose %s."), s->device);
    else snprintf(text, sizeof text, "%s", T("Ready"));
    y = ui_para(x, y + 10, w, UI_CENTRE, UI_SMALL, s->trouble ? UI_ALERT : UI_MUTED, text);
    if (s->percent >= 0 && !s->trouble) ui_bar(x, y + 10, w, 10, s->percent, 100);
}

static void account_row(int i, struct ui_row *out, void *ctx)
{
    (void)i, (void)ctx;
    out->text = T("Disconnect");
}

void spotify_setup_draw(void)
{
    struct spotify_setup s = spotify_setup();
    switch (page) {
    case CLOSED:
    case WELCOME: draw_welcome(); break;
    case GOING:
        if (!s.wifi) ui_empty(UI_ICON_WIFI, "Connect to Wi-Fi first", T("It's in Settings. Then this goes on by itself."));
        else if (!s.joined) draw_address(&s);
        else draw_steps(&s);
        ui_keys("Back", NULL, NULL);
        break;
    case ACCOUNT: {
        int step = setting(SET_large_text) ? 43 : 37, y = UI_TOP + step;
        char text[120];
        ui_title(T("Account"));
        ui_list_draw_in(&rows, 1, UI_TOP, y, account_row, NULL);
        snprintf(text, sizeof text, T("In Spotify's own apps this phone is called %s."), s.device);
        ui_para(UI_PAD, y + 12, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, UI_MUTED, text);
        ui_keys("Back", "Choose", NULL);
        break;
    }
    case SURE:
        ui_confirm(UI_ICON_WARNING, "Disconnect Spotify?", T("The keys, the sign-in and the player are deleted from this phone. Your playlists stay at Spotify."));
        ui_keys("Back", "Disconnect", NULL);
        break;
    }
}
