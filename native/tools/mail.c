// Mail: the folders, a mail, and what can be done with it. Writing is in
// mail-write.c, signing in in mail-accounts.c.
#include "app.h"
#include "lang.h"
#include "mail-news.h"
#include "mail-tool.h"
#include "messages.h"
#include "notices.h"
#include "os.h"
#include "platform.h"
#include "text.h"
#include "ui.h"
#include "viewer.h"
#include "web/app.h"
#include "when.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum { NOTE_MS = 3000 };

static enum { LIST, FOLDERS, MAIL, OPTIONS, SURE, LINKS, INVITE, KEEP } page;
static bool fresh, direct;          // Direct: another Tool opened this mail and gets it back
static int64_t account;             // 0 shows all of them together
static enum mail_folder folder;
static struct ui_list list, folders, options, links, replies;
static int64_t current;             // The mail that is open, or chosen in the list
static int wanted = -1;             // A file that opens once it's here
static bool asked;                  // The owner waits for this check
static const char *note;
static int64_t note_until;

static const char *const folder_names[MAIL_FOLDERS] = {
    N_("Inbox"), N_("Sent|folder"), N_("Drafts"), N_("Archive|folder"), N_("Spam"), N_("Trash")
};

static void say(const char *what, int64_t now)
{
    notices_hide(); // It takes the same place.
    note = what;
    note_until = now + NOTE_MS;
}
void mail_say(const char *what) { say(what, os_now()); }
static bool noted(int64_t now) { return note && now < note_until; }
static bool is_back(enum handset_key k) { return k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT; }

static const char *trouble_text(enum mail_trouble trouble)
{
    static const char *const texts[] = {
        [MAIL_OFFLINE] = N_("No connection. These are the mails on the phone."), [MAIL_SIGN_IN] = N_("Sign in again. See Accounts."),
        [MAIL_REFUSED] = N_("The mail server had a problem. Try again later."), [MAIL_FULL] = N_("The phone is full.")
    };
    return texts[trouble];
}

// --- the list ---

// Mails may have come or gone. Stay on the same one.
static void follow(void)
{
    struct mail_head h;
    int n = mail_count(account, folder);
    bool older = mail_older(account, folder);
    if (current && list.selected < n && mail_heads(account, folder, list.selected, &h, 1) && h.id != current)
        for (int i = 0; i < n && mail_heads(account, folder, i, &h, 1); ++i)
            if (h.id == current) { list.selected = i; break; }
    list.count = n + older;
    if (list.selected >= list.count) list.selected = list.count ? list.count - 1 : 0;
    current = list.selected < n && mail_heads(account, folder, list.selected, &h, 1) ? h.id : 0;
}

static void go_folder(enum mail_folder which)
{
    folder = which;
    list = (struct ui_list){0};
    current = 0;
    page = LIST;
    if (which != MAIL_DRAFTS) mail_check(account, which);
}

static void open_mail(int64_t id)
{
    current = id;
    mail_page_open(id);
    wanted = -1;
    page = MAIL;
    if (mail_page()) mail_read(id, true);
}

static enum app_action leave(void)
{
    if (direct) return APP_BACK;
    page = LIST;
    return APP_DRAW;
}

static enum app_action list_key(enum handset_key k, int64_t now)
{
    (void)now;
    follow();
    if (k == HS_BACK) {
        if (folder == MAIL_INBOX) return APP_BACK;
        go_folder(MAIL_INBOX);
    } else if (k == HS_LEFT_SOFT || k == HS_LEFT) {
        page = FOLDERS;
        folders = (struct ui_list){0};
    } else if (k == HS_RIGHT_SOFT) {
        mail_compose(MAIL_NEW, NULL, false);
        app_go(&mail_write_app);
    } else if (ui_list_key(&list, k)) {
        current = 0;
        follow();
    } else if (!list.count || (k != HS_OK && k != HS_RIGHT)) return APP_IGNORED;
    else if (!current) mail_fetch_older(account, folder);
    else if (folder == MAIL_DRAFTS) {
        mail_compose_draft(current);
        app_go(&mail_write_app);
    } else open_mail(current);
    return APP_DRAW;
}

static void list_row(int i, struct ui_row *out, void *today)
{
    static struct mail_head h;
    static char name[MAIL_NAME + 8], start[MAIL_SUBJECT + 40], tag[24];
    if (!mail_heads(account, folder, i, &h, 1)) {
        out->text = T("Older mails");
        out->detail = mail_busy() ? T("Loading") : T("Get them from the server");
        return;
    }
    readable(h.subject);
    readable(h.name);
    // The selected row is bold as well, so unread has a sign of its own.
    snprintf(name, sizeof name, "%s%s", h.unread ? "\u2022 " : "", *h.name ? folder == MAIL_DRAFTS ? mail_recipients(h.name) : h.name : T("Nobody yet"));
    snprintf(start, sizeof start, "%s%s", h.state == MAIL_FAILED ? T("Not sent: ") : h.state >= MAIL_WAITING ? T("Sending: ") : "",
             *h.subject ? h.subject : T("No subject"));
    when_short(tag, sizeof tag, h.when, *(const int64_t *)today);
    *out = (struct ui_row){ .icon = UI_ICON_NONE, .text = name, .detail = start, .tag = tag, .strong = h.unread };
}

static void draw_list(int64_t now)
{
    int64_t today = wall_clock(now);
    follow();
    ui_title(mail_busy() ? T("Checking") : T(folder_names[folder]));
    enum mail_trouble trouble = mail_trouble(account);
    if (asked && !mail_busy()) {
        asked = false;
        if (trouble && list.count) say(trouble_text(trouble), now);
    }
    if (list.count) ui_list_draw(&list, 2, list_row, &today);
    else if (mail_busy()) ui_empty(UI_ICON_MAIL, "Getting your mail", NULL);
    else if (trouble && folder != MAIL_DRAFTS) ui_empty(UI_ICON_WARNING, trouble == MAIL_OFFLINE ? "No connection" : trouble_text(trouble), NULL);
    else ui_empty(UI_ICON_MAIL, "No mails", NULL);
    ui_keys("Folders", !list.count ? NULL : current ? "Open" : "Load", "New");
}

// --- folders ---

enum { ROW_ACCOUNT, ROW_CHECK = MAIL_FOLDERS + 1, ROW_ACCOUNTS };
static int reading(struct mail_account out[MAIL_ACCOUNTS]) // Those with mail
{
    int n = 0, all = mail_accounts(out);
    for (int i = 0; i < all; ++i) if (out[i].mail) out[n++] = out[i];
    return n;
}
static int folder_first(void)
{
    struct mail_account all[MAIL_ACCOUNTS];
    return reading(all) > 1 ? 0 : 1;
}

static void next_account(void)
{
    struct mail_account all[MAIL_ACCOUNTS];
    int n = reading(all), at = -1;
    for (int i = 0; i < n; ++i) if (all[i].id == account) at = i;
    account = at + 1 < n ? all[at + 1].id : 0;
}

static enum app_action folders_key(enum handset_key k, int64_t now)
{
    (void)now;
    int first = folder_first(), row = folders.selected + first;
    folders.count = ROW_ACCOUNTS + 1 - first;
    if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) page = LIST, current = 0;
    else if (ui_list_key(&folders, k)) return APP_DRAW;
    else if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
    else if (row == ROW_ACCOUNT) next_account();
    else if (row == ROW_CHECK) {
        page = LIST;
        asked = true;
        current = 0;
        mail_check(account, folder == MAIL_DRAFTS ? MAIL_INBOX : folder);
    } else if (row == ROW_ACCOUNTS) {
        mail_accounts_start(false);
        app_go(&mail_accounts_app);
    } else go_folder((enum mail_folder)(row - 1));
    return APP_DRAW;
}

static void folder_row(int i, struct ui_row *out, void *ctx)
{
    static struct mail_account all[MAIL_ACCOUNTS];
    static char tag[16];
    int row = i + *(const int *)ctx, n = row == MAIL_INBOX + 1 ? mail_unread(account) : row == MAIL_DRAFTS + 1 ? mail_count(account, MAIL_DRAFTS) : 0;
    if (row == ROW_ACCOUNT) {
        out->text = T("Account");
        out->tag = T("All|accounts");
        for (int a = reading(all); a--;) if (all[a].id == account) out->tag = all[a].address;
    } else if (row == ROW_CHECK) out->text = T("Check now");
    else if (row == ROW_ACCOUNTS) out->text = T("Accounts");
    else {
        out->text = T(folder_names[row - 1]);
        if (n) {
            snprintf(tag, sizeof tag, "%d", n);
            out->tag = tag;
        }
    }
}

// --- what can be done with a mail ---

static enum option { REPLY, REPLY_ALL, FORWARD, SHOW_LINKS, UNREAD, TO_INBOX, TO_ARCHIVE, TO_SPAM, TO_TRASH } offered[9];

static void open_options(void)
{
    const struct mail *m = mail_page();
    int n = 0;
    if (!m) return;
    offered[n++] = REPLY;
    if (m->many) offered[n++] = REPLY_ALL;
    offered[n++] = FORWARD;
    if (m->links) offered[n++] = SHOW_LINKS;
    if (m->folder != MAIL_SENT) offered[n++] = UNREAD;
    if (m->folder != MAIL_INBOX && m->folder != MAIL_SENT) offered[n++] = TO_INBOX;
    if (m->folder != MAIL_ARCHIVE && m->folder != MAIL_SENT) offered[n++] = TO_ARCHIVE;
    if (m->folder == MAIL_INBOX) offered[n++] = TO_SPAM;
    offered[n++] = TO_TRASH;
    options = (struct ui_list){ .count = n };
    page = OPTIONS;
}

static enum app_action move(enum mail_folder to, const char *what, int64_t now)
{
    // The next one moves up under the same row.
    mail_move(current, to);
    current = 0;
    say(what, now);
    return leave();
}

static void write_to(enum mail_how how, bool all)
{
    page = MAIL;
    mail_compose(how, mail_page(), all);
    app_go(&mail_write_app);
}

static enum app_action options_key(enum handset_key k, int64_t now)
{
    if (ui_list_key(&options, k)) return APP_DRAW;
    if (is_back(k) || !mail_page()) return page = MAIL, APP_DRAW;
    if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
    switch (offered[options.selected]) {
    case REPLY: write_to(MAIL_REPLY, false); break;
    case REPLY_ALL: write_to(MAIL_REPLY, true); break;
    case FORWARD: write_to(MAIL_FORWARD, false); break;
    case SHOW_LINKS:
        links = (struct ui_list){ .count = mail_page()->links };
        page = LINKS;
        break;
    case UNREAD:
        mail_read(current, false);
        return leave();
    case TO_INBOX: return move(MAIL_INBOX, N_("Moved to the inbox"), now);
    case TO_ARCHIVE: return move(MAIL_ARCHIVE, N_("Moved to Archive"), now);
    case TO_SPAM: return move(MAIL_SPAM, N_("Moved to Spam"), now);
    case TO_TRASH:
        if (mail_page()->folder != MAIL_TRASH) return move(MAIL_TRASH, N_("Moved to Trash"), now);
        page = SURE;
    }
    return APP_DRAW;
}

static void option_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static const char *const names[] = {
        [REPLY] = N_("Reply"), [REPLY_ALL] = N_("Reply to all"), [FORWARD] = N_("Forward|mail"), [SHOW_LINKS] = N_("Links"),
        [UNREAD] = N_("Mark as unread"), [TO_INBOX] = N_("Move to the inbox"), [TO_ARCHIVE] = N_("Archive"),
        [TO_SPAM] = N_("This is spam"), [TO_TRASH] = N_("Delete")
    };
    out->text = T(names[offered[i]]);
}

static enum app_action sure_key(enum handset_key k, int64_t now)
{
    if (k == HS_OK) return move(MAIL_TRASH, N_("Deleted"), now);
    if (!is_back(k)) return APP_IGNORED;
    page = OPTIONS;
    return APP_DRAW;
}

// --- links ---

// The address of a link that writes a mail. Any subject or text in it is the sender's and stays out.
static const char *mail_address(const char *url)
{
    static char out[MAIL_ADDRESS];
    size_t n = 0;
    if (strncasecmp(url, "mailto:", 7)) return NULL;
    for (const char *c = url + 7; *c && !strchr("?,", *c) && n < sizeof out - 1; ++c) {
        unsigned code;
        if (*c == '%' && isxdigit((unsigned char)c[1]) && isxdigit((unsigned char)c[2]) && sscanf(c + 1, "%2x", &code) == 1) {
            if (code <= ' ' || code >= 127) break;
            out[n++] = (char)code;
            c += 2;
        } else out[n++] = *c;
    }
    out[n] = 0;
    return out;
}

static enum app_action links_key(enum handset_key k, int64_t now)
{
    static struct mail_link link;
    (void)now;
    if (ui_list_key(&links, k)) return APP_DRAW;
    if (is_back(k)) page = MAIL;
    else if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
    else if (!mail_link(current, links.selected, &link)) return APP_IGNORED;
    else if (mail_address(link.url)) {
        page = MAIL;
        mail_compose_to(mail_address(link.url));
        app_go(&mail_write_app);
    } else {
        web_app_choose(NULL);
        app_go(&web_app);
        web_app_start(link.url);
    }
    return APP_DRAW;
}

// Where it goes matters more than what it says.
static void link_row(int i, struct ui_row *out, void *ctx)
{
    static struct mail_link link;
    (void)ctx;
    if (!mail_link(current, i, &link)) return;
    readable(link.text);
    const char *address = mail_address(link.url);
    if (address) {
        out->text = *link.text ? link.text : address;
        out->detail = address;
        return;
    }
    char *site = strstr(link.url, "://");
    site = site ? site + 3 : link.url;
    site[strcspn(site, "/?#")] = 0;
    char *user = strrchr(site, '@');
    out->text = *link.text ? link.text : site;
    out->detail = user ? user + 1 : site;
}

// --- an invitation ---

static enum app_action invite_key(enum handset_key k, int64_t now)
{
    const struct mail *m = mail_page();
    if (is_back(k) || !m) page = MAIL;
    else if (m->invite.cancelled) return APP_IGNORED;
    else if (ui_list_key(&replies, k)) return APP_DRAW;
    else if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
    else {
        static const char *const said[] = { N_("Accepted"), N_("Maybe|reply"), N_("Declined") };
        char subject[MAIL_SUBJECT];
        snprintf(subject, sizeof subject, "%s: %.120s", T(said[replies.selected]), m->invite.title);
        mail_answer(current, (enum mail_reply)(replies.selected + MAIL_YES), subject);
        say(replies.selected == MAIL_NO - MAIL_YES ? "The organiser will know." : "It's in your calendar.", now);
        page = MAIL;
    }
    return APP_DRAW;
}

static void reply_row(int i, struct ui_row *out, void *ctx)
{
    static const char *const names[] = { N_("Accept"), N_("Maybe|reply"), N_("Decline") };
    out->text = T(names[i]);
    out->mark = (int)*(const enum mail_reply *)ctx == i + MAIL_YES ? UI_CHOSEN : UI_NOT_CHOSEN;
}

static void draw_invite(void)
{
    const struct mail *m = mail_page();
    bool large = ui_height(UI_BODY) > 22; // Then there's just room for all of it
    int w = UI_W - 2*UI_PAD, list_top = UI_BOTTOM - 3*(large ? 43 : 37) - 2;
    char date[40], time[40];
    ui_title(T("Invitation"));
    if (!m) return;
    const struct mail_invite *i = &m->invite;
    mail_when(date, time, i->start, i->end, i->all_day);
    int y = UI_TOP + (large ? 3 : 8), row = ui_height(UI_BODY) + (large ? 0 : 3);
    const char *title = *i->title ? i->title : m->subject;
    bool two = ui_para_height(w, UI_BOLD, title) <= 2 * ui_para_height(w, UI_BOLD, "A") + 4;
    y = (two ? ui_para : ui_text)(UI_PAD, y, w, UI_LEFT, UI_BOLD, UI_INK, title) + (large ? 2 : 6);
    ui_text(UI_PAD, y, w, UI_LEFT, UI_BODY, UI_INK, date);
    ui_text(UI_PAD, y += row, w, UI_LEFT, UI_BODY, UI_INK, time);
    y += row + (large ? 0 : 2);
    if (*i->place) y = ui_text(UI_PAD, y, w, UI_LEFT, UI_SMALL, UI_MUTED, i->place) + 2;
    if (i->cancelled) ui_para(UI_PAD, y + 8, w, UI_LEFT, UI_BODY, UI_ALERT, T("This event was cancelled."));
    else ui_list_draw_in(&replies, 1, list_top, UI_BOTTOM, reply_row, (void *)&i->reply);
    ui_keys("Back", i->cancelled ? NULL : "Choose", NULL);
}

// --- a mail ---

static void view(const struct mail_file *f)
{
    enum media_kind kind = media_kind(f->name, f->type);
    wanted = -1;
    if (kind == MEDIA_PICTURE) app_show("gallery", f->path);
    else if (kind == MEDIA_PDF) app_show("pdf", f->path);
    else page = KEEP;
}

static enum app_action mail_key(enum handset_key k, int64_t now)
{
    const struct mail *m = mail_page();
    struct mail_file f;
    if (k == HS_BACK || k == HS_LEFT || !m) return leave();
    int row = mail_page_chosen();
    if (mail_page_key(k)) return APP_DRAW;
    if (k == HS_RIGHT_SOFT) open_options();
    else if (k == HS_LEFT_SOFT) {
        if (m->folder == MAIL_INBOX) return move(MAIL_ARCHIVE, N_("Moved to Archive"), now);
        return leave();
    } else if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
    else if (row == MAIL_ROW_INVITE) {
        replies = (struct ui_list){ .count = 3, .selected = m->invite.reply ? (int)m->invite.reply - MAIL_YES : 0 };
        page = INVITE;
    } else if (row != MAIL_ROW_NONE) {
        if (!mail_file(current, row, &f)) return APP_IGNORED;
        if (f.is == MAIL_HERE) view(&f);
        else {
            wanted = row;
            mail_file_fetch(current, row);
        }
    } else if (k == HS_OK) write_to(MAIL_REPLY, false);
    else return APP_IGNORED;
    return APP_DRAW;
}

static enum app_action keep_key(enum handset_key k, int64_t now)
{
    struct mail_file f;
    if (is_back(k)) page = MAIL;
    else if (k != HS_OK || !mail_file(current, mail_page_chosen(), &f)) return APP_IGNORED;
    else {
        if (!viewer_save(f.path)) say("Couldn't save it", now);
        page = MAIL;
    }
    return APP_DRAW;
}

// --- the app ---

static enum app_action key(enum handset_key k, int64_t now)
{
    static enum app_action (*const keys[])(enum handset_key, int64_t) = {
        [LIST] = list_key, [FOLDERS] = folders_key, [MAIL] = mail_key, [OPTIONS] = options_key, [SURE] = sure_key,
        [LINKS] = links_key, [INVITE] = invite_key, [KEEP] = keep_key
    };
    struct mail_account all[MAIL_ACCOUNTS];
    bool said = note != NULL;
    note = NULL;
    fresh = false;
    if (!reading(all) && page <= FOLDERS) { // The first time
        if (k == HS_OK || k == HS_RIGHT_SOFT) {
            mail_accounts_start(!mail_accounts(all));
            app_go(&mail_accounts_app);
            return APP_DRAW;
        }
        return is_back(k) ? APP_BACK : APP_IGNORED;
    }
    enum app_action did = keys[page](k, now);
    return said && did == APP_IGNORED ? APP_DRAW : did;
}

static void draw(int64_t now)
{
    struct mail_account all[MAIL_ACCOUNTS];
    int first = folder_first();
    const struct mail *m;
    mail_seen();
    if (!reading(all) && page <= FOLDERS) {
        ui_empty(UI_ICON_MAIL, "No account yet", NULL);
        ui_keys("Back", mail_accounts(all) ? "Accounts" : "Add", NULL);
        return;
    }
    switch (page) {
    case LIST: draw_list(now); break;
    case FOLDERS:
        folders.count = ROW_ACCOUNTS + 1 - first;
        ui_list_draw(&folders, 1, folder_row, &first);
        ui_keys("Back", folders.selected + first ? "Open" : "Change", NULL);
        break;
    case MAIL:
        m = mail_page();
        ui_title(T(folder_names[m ? m->folder : folder]));
        mail_page_draw(now);
        ui_keys(m && m->folder == MAIL_INBOX ? "Archive" : "Back", !m ? NULL : mail_page_chosen() == MAIL_ROW_NONE ? "Reply" : "Open",
                m ? "Options" : NULL);
        break;
    case OPTIONS:
        ui_list_draw(&options, 1, option_row, NULL);
        ui_keys("Back", "Choose", NULL);
        break;
    case SURE:
        ui_confirm(UI_ICON_DELETE, "Delete this mail for good?", mail_page() ? mail_page()->subject : NULL);
        ui_keys("Back", "Delete", NULL);
        break;
    case LINKS:
        ui_title(T("Links"));
        ui_list_draw(&links, 2, link_row, NULL);
        ui_keys("Back", "Open", NULL);
        break;
    case INVITE: draw_invite(); break;
    case KEEP: {
        static struct mail_file f;
        if (!mail_file(current, mail_page_chosen(), &f)) *f.name = *f.path = 0;
        ui_empty(UI_ICON_ATTACHMENT, "The phone can't show this file", f.name);
        ui_keys("Back", *f.path ? viewer_save_label(f.path) : NULL, NULL);
    } }
    if (noted(now)) ui_note(note);
    else viewer_note(now);
}

static int64_t next(int64_t now)
{
    // Opens the file that the owner waits for. This may be between two keys.
    struct mail_file f;
    if (page == MAIL && wanted >= 0 && wanted == mail_page_chosen() && mail_file(current, wanted, &f)) {
        if (f.is == MAIL_HERE) view(&f);
        else if (f.is == MAIL_GONE) {
            wanted = -1;
            say("The file didn't come. Try again.", now);
        }
        if (wanted < 0) return now;
    }
    return noted(now) ? note_until : viewer_next(now);
}

static void open(int64_t now)
{
    (void)now;
    page = LIST;
    list = (struct ui_list){0};
    account = current = 0;
    folder = MAIL_INBOX;
    wanted = -1;
    note = NULL;
    fresh = true;
    direct = asked = false;
    mail_check(0, MAIL_INBOX);
}

// After open() if this Tool wasn't open yet. Back then returns to the other one.
static void show(const char *arg)
{
    bool came = fresh;
    if (!strncmp(arg, "to:", 3)) mail_compose_to(arg + 3);
    else if (!strncmp(arg, "attach:", 7)) mail_compose_file(arg + 7);
    else if (!strncmp(arg, "draft:", 6)) mail_compose_draft(strtoll(arg + 6, NULL, 10));
    else {
        direct |= came && *arg;
        if (*arg) open_mail(strtoll(arg, NULL, 10));
        return;
    }
    app_go(&mail_write_app);
}

const struct app mail_app = { .name = N_("Mail"), .open = open, .close = viewer_forget, .key = key, .draw = draw, .next = next, .show = show };
