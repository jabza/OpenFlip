// The accounts of Mail and Calendar: signing in, what each is used for, and how
// often the phone looks for something new.
#include "app.h"
#include "lang.h"
#include "mail-tool.h"
#include "os.h"
#include "settings.h"
#include "text.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define APP_PASSWORDS "https://myaccount.google.com/apppasswords"

static enum { LIST, KINDS, ADDRESS, HELP, PASSWORD, SERVERS, SERVER, WAIT, CODE, FAILED, ONE, NAME, CALENDARS, SURE, EVERY, NEWS } page;
static struct mail_account all[MAIL_ACCOUNTS], one;
static int count;
static struct ui_list list, kinds, rows, choice, servers, calendars;
static enum mail_kind kind;
static char address[MAIL_ADDRESS], password[64], name[MAIL_NAME];
static struct mail_servers asked;
static struct ui_editor editor;
static bool started;            // Opened to add one: Back leaves

static bool is_back(enum handset_key k) { return k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT; }

static const int minutes[] = { 0, 15, 30, 60, 180 };
static const char *const every[] = { N_("When I open Mail"), N_("Every 15 minutes"), N_("Every 30 minutes"), N_("Every hour"), N_("Every 3 hours") };
static const char *const news[] = { N_("Don't tell me"), N_("Show a notice"), N_("Notice and sound") };

static int every_index(void)
{
    int at = 0;
    for (int i = 0; i < COUNT(minutes); ++i) if (minutes[i] <= setting(SET_mail_every)) at = i;
    return at;
}

void mail_accounts_start(bool add)
{
    started = add;
    list = kinds = (struct ui_list){0};
    page = add ? KINDS : LIST;
}

// --- signing in ---

static void forget(void) { memset(password, 0, sizeof password); }

static void type(int where, char *text, int size)
{
    ui_editor_open(&editor, text, size);
    editor.mode = where == NAME ? UI_ABC_ONCE : UI_LOWER;
    editor.secret = where == PASSWORD && kind != MAIL_GOOGLE; // Google shows its own once, so it can be read here as well.
    page = where;
}

static void sign_in(void)
{
    char clean[sizeof password];
    size_t n = 0;
    // Google writes its app passwords in groups of four.
    for (const char *c = password; *c; ++c) if (kind != MAIL_GOOGLE || *c != ' ') clean[n++] = *c;
    clean[n] = 0;
    mail_sign_in(kind, address, clean, &asked);
    memset(clean, 0, sizeof clean);
    page = WAIT;
}

static enum app_action kinds_key(enum handset_key k)
{
    kinds.count = 3;
    if (ui_list_key(&kinds, k)) return APP_DRAW;
    if (is_back(k)) {
        if (started) return APP_BACK;
        page = LIST;
    } else if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
    else {
        kind = (enum mail_kind)kinds.selected;
        *address = 0;
        forget();
        memset(&asked, 0, sizeof asked);
        if (kind == MAIL_OUTLOOK) sign_in();
        else type(ADDRESS, address, sizeof address);
    }
    return APP_DRAW;
}

static enum app_action address_key(enum handset_key k, int64_t now)
{
    enum ui_edit did = ui_editor_key(&editor, k, now);
    if (did == UI_EDIT_CANCEL) page = KINDS;
    else if (did == UI_EDIT_DONE) {
        size_t n = strlen(address);
        if (kind == MAIL_GOOGLE && n && !strchr(address, '@') && n + 11 < sizeof address) strcpy(address + n, "@gmail.com");
        char *at = strchr(address, '@');
        if (!at || at == address || !strchr(at, '.') || strchr(address, ' ')) editor.error = N_("The address isn't complete");
        else if (kind == MAIL_GOOGLE) page = HELP;
        else type(PASSWORD, password, sizeof password);
    }
    return did == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
}

static enum app_action password_key(enum handset_key k, int64_t now)
{
    enum ui_edit did = ui_editor_key(&editor, k, now);
    if (did == UI_EDIT_CANCEL) {
        forget();
        if (kind == MAIL_GOOGLE) page = HELP;
        else type(ADDRESS, address, sizeof address);
    } else if (did == UI_EDIT_DONE) {
        int letters = 0;
        for (const char *c = password; *c; ++c) letters += *c != ' ';
        if (!letters) editor.error = N_("Type the password");
        else if (kind == MAIL_GOOGLE && letters != 16) editor.error = N_("It has 16 letters");
        else sign_in();
    }
    return did == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
}

static char *server_field(int i) { return i == 0 ? asked.imap : i == 1 ? asked.smtp : asked.user; }
static enum app_action servers_key(enum handset_key k, int64_t now)
{
    if (page == SERVER) {
        enum ui_edit did = ui_editor_key(&editor, k, now);
        if (did == UI_EDIT_DONE || did == UI_EDIT_CANCEL) page = SERVERS;
        return did == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
    }
    servers.count = 4;
    if (ui_list_key(&servers, k)) return APP_DRAW;
    if (is_back(k)) type(PASSWORD, password, sizeof password);
    else if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
    else if (servers.selected < 3)
        type(SERVER, server_field(servers.selected), servers.selected == 2 ? (int)sizeof asked.user : (int)sizeof asked.imap);
    else if (*asked.imap && *asked.smtp) sign_in();
    else return APP_IGNORED;
    return APP_DRAW;
}

// What the service says while one of these pages is open
static void follow(void)
{
    if (page != WAIT && page != CODE) return;
    switch (mail_signing().state) {
    case MAIL_SIGN_IDLE: case MAIL_SIGN_BUSY: break;
    case MAIL_SIGN_CODE: page = CODE; break;
    case MAIL_SIGN_SERVERS:
        servers = (struct ui_list){0};
        if (!*asked.user) COPY(asked.user, address);
        page = SERVERS;
        break;
    case MAIL_SIGN_DONE:
        forget();
        mail_sign_stop();
        mail_say(N_("Signed in. Your mail is on its way."));
        page = LIST;
        list.selected = 0;
        break;
    default: page = FAILED;
    }
}

static enum app_action wait_key(enum handset_key k)
{
    if (page == FAILED && k == HS_OK) {
        enum mail_signing state = mail_signing().state;
        mail_sign_stop();
        if (state == MAIL_SIGN_WRONG && kind != MAIL_OUTLOOK) type(PASSWORD, password, sizeof password);
        else if (state == MAIL_SIGN_UNAVAILABLE) page = KINDS;
        else sign_in();
        return APP_DRAW;
    }
    if (!is_back(k)) return APP_IGNORED;
    mail_sign_stop();
    forget();
    page = KINDS;
    return APP_DRAW;
}

// --- one account ---

enum { ROW_NAME, ROW_MAIL, ROW_CALENDAR, ROW_CALENDARS, ROW_SIGN_IN, ROW_REMOVE, ROW_MOST };
static int offered[ROW_MOST];
static int own_calendars(struct calendar *out, int max)
{
    static struct calendar found[32];
    int n = 0, every_one = mail_calendars(found, 32);
    for (int i = 0; i < every_one; ++i) if (found[i].account == one.id && n < max) out[n++] = found[i];
    return n;
}
static void offer(void)
{
    struct calendar some[2];
    int n = 0;
    for (int i = 0; i < count; ++i) if (all[i].id == one.id) one = all[i];
    offered[n++] = ROW_NAME;
    offered[n++] = ROW_MAIL;
    offered[n++] = ROW_CALENDAR;
    if (one.calendar && own_calendars(some, 2) > 1) offered[n++] = ROW_CALENDARS;
    if (one.trouble == MAIL_SIGN_IN) offered[n++] = ROW_SIGN_IN;
    offered[n++] = ROW_REMOVE;
    rows.count = n;
    if (rows.selected >= n) rows.selected = n - 1;
}

static enum app_action one_key(enum handset_key k)
{
    offer();
    if (ui_list_key(&rows, k)) return APP_DRAW;
    if (is_back(k)) return page = LIST, APP_DRAW;
    if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
    switch (offered[rows.selected]) {
    case ROW_NAME:
        COPY(name, one.name);
        type(NAME, name, sizeof name);
        break;
    case ROW_MAIL: one.mail = !one.mail; mail_account_save(&one); break;
    case ROW_CALENDAR: one.calendar = !one.calendar; mail_account_save(&one); break;
    case ROW_CALENDARS: calendars = (struct ui_list){0}; page = CALENDARS; break;
    case ROW_SIGN_IN:
        kind = one.kind;
        COPY(address, one.address);
        forget();
        memset(&asked, 0, sizeof asked);
        if (kind == MAIL_OUTLOOK) sign_in();
        else if (kind == MAIL_GOOGLE) page = HELP;
        else type(PASSWORD, password, sizeof password);
        break;
    default: page = SURE;
    }
    return APP_DRAW;
}

static enum app_action list_key(enum handset_key k)
{
    list.count = count + 3;
    if (ui_list_key(&list, k)) return APP_DRAW;
    if (is_back(k)) return APP_BACK;
    if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
    int row = list.selected - count;
    if (row < 0) {
        one = all[list.selected];
        rows = (struct ui_list){0};
        page = ONE;
    } else if (row == 0) {
        kinds = (struct ui_list){0};
        started = false;
        page = KINDS;
    } else {
        choice = (struct ui_list){ .selected = row == 1 ? every_index() : setting(SET_mail_news) };
        page = row == 1 ? EVERY : NEWS;
    }
    return APP_DRAW;
}

static enum app_action choice_key(enum handset_key k)
{
    choice.count = page == EVERY ? COUNT(every) : COUNT(news);
    if (ui_list_key(&choice, k)) return APP_DRAW;
    if (k == HS_OK || k == HS_RIGHT) setting_set(page == EVERY ? SET_mail_every : SET_mail_news, page == EVERY ? minutes[choice.selected] : choice.selected);
    else if (!is_back(k)) return APP_IGNORED;
    page = LIST;
    return APP_DRAW;
}

static enum app_action calendars_key(enum handset_key k)
{
    static struct calendar own[32];
    calendars.count = own_calendars(own, 32);
    if (ui_list_key(&calendars, k)) return APP_DRAW;
    if (is_back(k)) page = ONE;
    else if ((k != HS_OK && k != HS_RIGHT) || !calendars.count) return APP_IGNORED;
    else mail_calendar_show(own[calendars.selected].id, !own[calendars.selected].shown);
    return APP_DRAW;
}

static enum app_action key(enum handset_key k, int64_t now)
{
    count = mail_accounts(all);
    follow();
    switch (page) {
    case LIST: return list_key(k);
    case KINDS: return kinds_key(k);
    case ADDRESS: return address_key(k, now);
    case HELP:
        if (k == HS_OK) type(PASSWORD, password, sizeof password);
        else if (is_back(k)) type(ADDRESS, address, sizeof address);
        else return APP_IGNORED;
        return APP_DRAW;
    case PASSWORD: return password_key(k, now);
    case SERVERS: case SERVER: return servers_key(k, now);
    case WAIT: case CODE: case FAILED: return wait_key(k);
    case ONE: return one_key(k);
    case NAME: {
        enum ui_edit did = ui_editor_key(&editor, k, now);
        if (did == UI_EDIT_DONE) {
            COPY(one.name, name);
            mail_account_save(&one);
        }
        if (did == UI_EDIT_DONE || did == UI_EDIT_CANCEL) page = ONE;
        return did == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
    }
    case CALENDARS: return calendars_key(k);
    case EVERY: case NEWS: return choice_key(k);
    case SURE:
        if (k == HS_OK) {
            mail_account_remove(one.id);
            list.selected = 0;
            page = LIST;
        } else if (is_back(k)) page = ONE;
        else return APP_IGNORED;
        return APP_DRAW;
    }
    return APP_IGNORED;
}

// --- drawing ---

static void list_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    int row = i - count;
    if (row < 0) {
        const struct mail_account *a = &all[i];
        out->text = a->address;
        bool shut = a->calendar && (a->calendar_trouble == MAIL_SIGN_IN || a->calendar_trouble == MAIL_REFUSED);
        out->detail = a->trouble == MAIL_SIGN_IN ? T("Sign in again") : shut ? T("No access to the calendar") : a->mail && a->calendar ? T("Mail and calendar") :
                      a->mail ? T("Mail") : a->calendar ? T("Calendar") : T("Off|account");
    } else if (row == 0) {
        out->text = T("Add account");
        out->detail = "Google, Outlook, IMAP";
    } else {
        out->text = row == 1 ? T("Check for mail") : T("When mail comes");
        out->detail = T(row == 1 ? every[every_index()] : news[setting(SET_mail_news)]);
    }
}

static void kind_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static const char *const names[] = { "Google", "Outlook", N_("Another provider") };
    static const char *const details[] = { N_("Gmail and Google Calendar"), N_("Outlook and Microsoft 365"), N_("With IMAP") };
    out->text = T(names[i]);
    out->detail = T(details[i]);
}

static void one_row(int i, struct ui_row *out, void *ctx)
{
    static const char *const names[ROW_MOST] = {
        N_("Your name"), N_("Mail"), N_("Calendar"), N_("Calendars"), N_("Sign in again"), N_("Remove account")
    };
    (void)ctx;
    int row = offered[i];
    out->text = T(names[row]);
    if (row == ROW_NAME) out->tag = one.name;
    if (row == ROW_MAIL) out->mark = one.mail ? UI_ON : UI_OFF;
    if (row == ROW_CALENDAR) out->mark = one.calendar ? UI_ON : UI_OFF;
}

static void calendar_row(int i, struct ui_row *out, void *ctx)
{
    const struct calendar *own = ctx;
    out->text = own[i].name;
    out->mark = own[i].shown ? UI_ON : UI_OFF;
}

static void server_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static const char *const names[] = { N_("Incoming (IMAP)"), N_("Outgoing (SMTP)"), N_("User name"), N_("Sign in") };
    out->text = T(names[i]);
    out->detail = i == 3 ? NULL : *server_field(i) ? server_field(i) : T("Not set");
}

static void choice_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->text = T(page == EVERY ? every[i] : news[i]);
    out->mark = i == (page == EVERY ? every_index() : setting(SET_mail_news)) ? UI_CHOSEN : UI_NOT_CHOSEN;
}

static void draw_field(const char *title, const char *centre, const char *more)
{
    int y = UI_TOP + 8, h = ui_height(UI_BODY) + 14;
    bool symbols = editor.symbol >= 0;
    ui_title(title);
    ui_editor_draw(&editor, y, h);
    ui_editor_hint(&editor, y += h + 6);
    if (more && !symbols && !editor.error) ui_para(UI_PAD, y + ui_height(UI_SMALL) + 10, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, UI_MUTED, more);
    ui_keys("Back", symbols ? "Insert" : centre, symbols ? NULL : UI_ERASE);
}

// Large text leaves little room, and a code needs 74 for two pixels per dot, 103 for three.
static int gap(void) { return ui_height(UI_BODY) > 22 ? 2 : 6; }
// As large as the lines below it allow. Returns where those begin.
static int draw_qr(int y, int below, const char *url)
{
    int size = UI_BOTTOM - 1 - below - 4 - y;
    if (size > 108) size = 108;
    ui_qr((UI_W - size) / 2, y, size, url);
    return y + size + 4;
}

static void draw_help(void)
{
    int w = UI_W - 2*UI_PAD, y = UI_TOP + gap();
    ui_title("Google");
    y = ui_para(UI_PAD, y, w, UI_LEFT, UI_SMALL, UI_INK,
                T("The phone needs its own password from Google. Scan this with another device and make one.")) + gap();
    y = draw_qr(y, 2*ui_height(UI_SMALL), APP_PASSWORDS);
    y = ui_text(0, y, UI_W, UI_CENTRE, UI_SMALL, UI_ACCENT, "myaccount.google.com/");
    ui_text(0, y, UI_W, UI_CENTRE, UI_SMALL, UI_ACCENT, "apppasswords");
    ui_keys("Back", "Next", NULL);
}

static void draw_code(void)
{
    struct mail_sign_in s = mail_signing();
    int w = UI_W - 2*UI_PAD, y = UI_TOP + gap();
    const char *site = strstr(s.url, "://");
    ui_title("Outlook");
    y = ui_para(UI_PAD, y, w, UI_LEFT, UI_SMALL, UI_INK, T("Scan this with another device, or open the page there, and type the code.")) + gap();
    y = draw_qr(y, ui_height(UI_SMALL) + 6 + ui_height(UI_BOLD), s.url);
    y = ui_text(0, y, UI_W, UI_CENTRE, UI_SMALL, UI_ACCENT, site ? site + (strncmp(site, "://www.", 7) ? 3 : 7) : s.url) + 6;
    ui_text(0, y, UI_W, UI_CENTRE, UI_BOLD, UI_INK, s.code);
    ui_keys("Cancel", NULL, NULL);
}

static void draw_failed(void)
{
    const char *title = N_("That didn't work"), *detail = T("Try again later."), *centre = N_("Try again");
    switch (mail_signing().state) {
    case MAIL_SIGN_WRONG:
        title = N_("Wrong password");
        detail = kind == MAIL_GOOGLE ? T("Use an app password, not the one of your Google account.") : T("Some providers want an app password here. Look on their site.");
        if (kind == MAIL_OUTLOOK) title = N_("Not allowed"), detail = T("The sign-in was declined.");
        break;
    case MAIL_SIGN_OFFLINE: title = N_("No connection"), detail = T("Turn on Wi-Fi or mobile data."); break;
    case MAIL_SIGN_EXPIRED: title = N_("The code is too old"), detail = NULL, centre = N_("New code"); break;
    case MAIL_SIGN_UNAVAILABLE: title = N_("Outlook isn't ready yet"), detail = T("This version can't sign in there."), centre = "OK"; break;
    default: break;
    }
    ui_empty(UI_ICON_WARNING, title, detail);
    ui_keys("Back", centre, NULL);
}

static void draw(int64_t now)
{
    static struct calendar own[32];
    (void)now;
    count = mail_accounts(all);
    follow();
    switch (page) {
    case LIST:
        ui_title(T("Accounts"));
        list.count = count + 3;
        ui_list_draw(&list, 2, list_row, NULL);
        ui_keys("Back", list.selected < count ? "Open" : list.selected == count ? "Add" : "Change", NULL);
        break;
    case KINDS:
        ui_title(T("Add account"));
        kinds.count = 3;
        ui_list_draw(&kinds, 2, kind_row, NULL);
        ui_keys("Back", "Choose", NULL);
        break;
    case ADDRESS: draw_field(kind == MAIL_GOOGLE ? T("Google address") : T("Mail address"), "Next", kind == MAIL_GOOGLE ? T("You can leave out @gmail.com.") : NULL); break;
    case HELP: draw_help(); break;
    case PASSWORD:
        draw_field(kind == MAIL_GOOGLE ? T("App password") : T("Password"), "Sign in", kind == MAIL_GOOGLE ? T("The 16 letters that Google showed. Spaces don't matter.") : NULL);
        break;
    case SERVERS:
        ui_title(T("Servers"));
        servers.count = 4;
        ui_list_draw(&servers, 2, server_row, NULL);
        ui_keys("Back", servers.selected < 3 ? "Change" : *asked.imap && *asked.smtp ? "Sign in" : NULL, NULL);
        break;
    case SERVER: draw_field(servers.selected == 2 ? T("User name") : T("Server"), "Done", NULL); break;
    case WAIT:
        ui_empty(UI_ICON_MAIL, "Signing in", kind == MAIL_OUTLOOK ? NULL : address);
        ui_keys("Cancel", NULL, NULL);
        break;
    case CODE: draw_code(); break;
    case FAILED: draw_failed(); break;
    case ONE:
        offer();
        ui_title(one.address);
        ui_list_draw(&rows, 1, one_row, NULL);
        ui_keys("Back", offered[rows.selected] == ROW_CALENDARS ? "Open" : offered[rows.selected] == ROW_REMOVE ? "Remove" :
                        offered[rows.selected] == ROW_SIGN_IN ? "Sign in" : "Change", NULL);
        break;
    case NAME: draw_field(T("Your name"), "Save", T("Others see it on your mails.")); break;
    case CALENDARS:
        ui_title(T("Calendars"));
        calendars.count = own_calendars(own, 32);
        ui_list_draw(&calendars, 1, calendar_row, own);
        ui_keys("Back", "Change", NULL);
        break;
    case EVERY: case NEWS:
        ui_title(page == EVERY ? T("Check for mail") : T("When mail comes"));
        choice.count = page == EVERY ? COUNT(every) : COUNT(news);
        ui_list_draw(&choice, 1, choice_row, NULL);
        ui_keys("Back", "Choose", NULL);
        break;
    case SURE:
        ui_title(one.address);
        ui_confirm(UI_ICON_DELETE, "Remove this account?", T("Its mails and events go from the phone. They stay with the provider."));
        ui_keys("Back", "Remove", NULL);
    }
}

static bool editing(void) { return page == ADDRESS || page == PASSWORD || page == SERVER || page == NAME; }
static int64_t next(int64_t now)
{
    if (!editing()) return APP_IDLE;
    if (ui_editor_tick(&editor, now)) return now;
    int64_t letter = ui_editor_due(&editor);
    return letter ? letter : APP_IDLE;
}
static void close(void)
{
    if (page == WAIT || page == CODE || page == FAILED) mail_sign_stop();
    forget();
}
static bool typing(void) { return editing() && ui_editor_holds(&editor); }

const struct app mail_accounts_app = {
    .name = N_("Accounts"), .close = close, .key = key, .draw = draw, .next = next, .typing = typing
};
