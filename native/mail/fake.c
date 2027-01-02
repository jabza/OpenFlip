// Mail without a network, for the PC and the browser. Google takes any address
// and a password of 16 letters. Outlook waits a few seconds for its code.
#define _POSIX_C_SOURCE 200809L
#include "fake.h"
#include "events.h"
#include "platform.h"
#include "text.h"
#include "when.h"
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum { MAILS = 120, DRAFTS = 20, CALENDARS = 8, AGENDA = 60, FILES = 4, LINKS = 4, NEWS = 4, HOUR = 3600000, MINUTE = 60000 };
enum { CHECK_MS = 1200, TEXT_MS = 500, FILE_MS = 1500, SEND_MS = 1500, SIGN_MS = 1500, CODE_MS = 9000 };

struct stored {
    struct mail mail;
    const char *text;
    struct mail_link link[LINKS];
    struct mail_file file[FILES];
    int64_t file_at[FILES], text_at;
    bool unread;
};
static struct {
    bool changed;
    unsigned version;
    int64_t now, id;
    struct mail_account accounts[MAIL_ACCOUNTS];
    struct stored mails[MAILS];
    struct mail_draft drafts[DRAFTS], sent;
    int64_t written[DRAFTS], send_at[DRAFTS];
    struct calendar calendars[CALENDARS];
    struct agenda events[AGENDA];
    struct mail_event_news news[NEWS];
    int account_count, mail_count, draft_count, calendar_count, event_count, news_count, checks;
    bool was_sent, older;
    enum mail_trouble next;
    int64_t busy_until, sign_until;
    struct mail_sign_in sign;
    struct mail_account signing;
} f;

// --- accounts ---

int mail_accounts(struct mail_account out[MAIL_ACCOUNTS])
{
    memcpy(out, f.accounts, sizeof f.accounts);
    return f.account_count;
}
static struct mail_account *account(int64_t id)
{
    for (int i = 0; i < f.account_count; ++i) if (f.accounts[i].id == id) return &f.accounts[i];
    return NULL;
}
void mail_account_save(const struct mail_account *a)
{
    struct mail_account *old = account(a->id);
    if (!old) return;
    COPY(old->name, a->name);
    old->mail = a->mail;
    old->calendar = a->calendar;
    f.changed = true;
}
void mail_account_remove(int64_t id)
{
    int n = 0;
    for (int i = 0; i < f.mail_count; ++i) if (f.mails[i].mail.account != id) f.mails[n++] = f.mails[i];
    f.mail_count = n;
    n = 0;
    for (int i = 0; i < f.event_count; ++i) {
        bool gone = false;
        for (int c = 0; c < f.calendar_count; ++c)
            gone |= f.calendars[c].id == f.events[i].calendar && f.calendars[c].account == id;
        if (!gone) f.events[n++] = f.events[i];
    }
    f.event_count = n;
    n = 0;
    for (int i = 0; i < f.calendar_count; ++i) if (f.calendars[i].account != id) f.calendars[n++] = f.calendars[i];
    f.calendar_count = n;
    n = 0;
    for (int i = 0; i < f.account_count; ++i) if (f.accounts[i].id != id) f.accounts[n++] = f.accounts[i];
    f.account_count = n;
    f.changed = true;
}

static int64_t add_account(enum mail_kind kind, const char *address)
{
    for (int i = 0; i < f.account_count; ++i)
        if (!strcmp(f.accounts[i].address, address)) return f.accounts[i].trouble = MAIL_FINE, f.accounts[i].id;
    if (f.account_count == MAIL_ACCOUNTS) return 0;
    struct mail_account *a = &f.accounts[f.account_count++];
    *a = (struct mail_account){ .id = ++f.id, .kind = kind, .mail = true, .calendar = kind != MAIL_OTHER };
    COPY(a->address, address);
    COPY(a->name, "Alex Example");
    if (a->calendar && f.calendar_count < CALENDARS) {
        struct calendar *c = &f.calendars[f.calendar_count++];
        *c = (struct calendar){ .id = ++f.id, .account = a->id, .writable = true, .shown = true };
        COPY(c->name, kind == MAIL_GOOGLE ? address : "Calendar");
    }
    return a->id;
}

struct mail_sign_in mail_signing(void) { return f.sign; }
void mail_sign_in(enum mail_kind kind, const char *address, const char *password, const struct mail_servers *servers)
{
    f.signing = (struct mail_account){ .kind = kind };
    COPY(f.signing.address, kind == MAIL_OUTLOOK ? "alex@outlook.example" : address);
    f.sign = (struct mail_sign_in){ .state = MAIL_SIGN_BUSY };
    f.sign_until = f.now + SIGN_MS;
    f.signing.trouble = f.next ? f.next : kind == MAIL_GOOGLE && strlen(password) != 16 ? MAIL_SIGN_IN :
                        kind == MAIL_OTHER && !*servers->imap ? MAIL_REFUSED : MAIL_FINE;
    f.changed = true;
}
void mail_sign_stop(void) { f.sign = (struct mail_sign_in){0}; }
static void sign_tick(void)
{
    if ((f.sign.state != MAIL_SIGN_BUSY && f.sign.state != MAIL_SIGN_CODE) || f.now < f.sign_until) return;
    f.changed = true;
    if (f.sign.state == MAIL_SIGN_BUSY && f.signing.kind == MAIL_OUTLOOK && !f.signing.trouble) {
        f.sign = (struct mail_sign_in){ .state = MAIL_SIGN_CODE, .code = "HK4T9QRM", .url = "https://www.microsoft.com/link" };
        f.sign_until = f.now + CODE_MS;
        return;
    }
    f.sign.state = f.signing.trouble == MAIL_OFFLINE ? MAIL_SIGN_OFFLINE : f.signing.trouble == MAIL_SIGN_IN ? MAIL_SIGN_WRONG :
                   f.signing.trouble ? MAIL_SIGN_SERVERS : MAIL_SIGN_DONE;
    if (f.sign.state == MAIL_SIGN_DONE) add_account(f.signing.kind, f.signing.address);
}

// --- mails ---

static struct stored *stored(int64_t id)
{
    for (int i = 0; i < f.mail_count; ++i) if (f.mails[i].mail.id == id) return &f.mails[i];
    return NULL;
}
static bool fits(const struct mail *m, int64_t wanted, enum mail_folder folder)
{
    return m->folder == folder && (!wanted || m->account == wanted) && account(m->account)->mail;
}
static int listed(int64_t wanted, enum mail_folder folder, int first, struct mail_head *out, int max)
{
    int n = 0;
    for (int64_t before = INT64_MAX;;) { // By time, without sorting the store
        struct mail_head best = {0};
        if (folder == MAIL_DRAFTS) {
            for (int i = 0; i < f.draft_count; ++i) {
                const struct mail_draft *d = &f.drafts[i];
                if ((wanted && d->account != wanted) || f.written[i] >= before || f.written[i] <= best.when) continue;
                best = (struct mail_head){ .id = d->id, .when = f.written[i], .state = d->state };
                COPY(best.name, d->to);
                COPY(best.subject, d->subject);
            }
        } else for (int i = 0; i < f.mail_count; ++i) {
            const struct mail *m = &f.mails[i].mail;
            if (!fits(m, wanted, folder) || m->when >= before || m->when <= best.when) continue;
            best = (struct mail_head){ .id = m->id, .when = m->when, .unread = f.mails[i].unread };
            COPY(best.name, folder == MAIL_SENT ? m->to : m->name);
            COPY(best.subject, m->subject);
        }
        if (!best.id) return n;
        before = best.when;
        if (first-- > 0) continue;
        if (!out) ++n;
        else if (n < max) out[n++] = best;
        else return n;
    }
}
int mail_count(int64_t wanted, enum mail_folder folder) { return listed(wanted, folder, 0, NULL, 0); }
int mail_heads(int64_t wanted, enum mail_folder folder, int first, struct mail_head *out, int max)
{
    return listed(wanted, folder, first, out, max);
}
int mail_unread(int64_t wanted)
{
    int n = 0;
    for (int i = 0; i < f.mail_count; ++i) n += f.mails[i].unread && fits(&f.mails[i].mail, wanted, MAIL_INBOX);
    return n;
}
bool mail_older(int64_t wanted, enum mail_folder folder) { (void)wanted; return f.older && folder == MAIL_INBOX; }
void mail_fetch_older(int64_t wanted, enum mail_folder folder) { mail_check(wanted, folder); f.older = false; }
void mail_check(int64_t wanted, enum mail_folder folder)
{
    (void)wanted, (void)folder;
    ++f.checks;
    f.busy_until = f.now + CHECK_MS;
    f.changed = true;
}
bool mail_busy(void) { return f.busy_until != 0; }
enum mail_trouble mail_trouble(int64_t wanted)
{
    enum mail_trouble worst = MAIL_FINE;
    for (int i = 0; i < f.account_count; ++i)
        if ((!wanted || f.accounts[i].id == wanted) && f.accounts[i].trouble > worst) worst = f.accounts[i].trouble;
    return worst;
}
bool mail_get(int64_t id, struct mail *out)
{
    struct stored *s = stored(id);
    if (!s) return false;
    if (s->mail.text_is == MAIL_AWAY) {
        s->mail.text_is = MAIL_COMING;
        s->text_at = f.now + TEXT_MS;
    }
    *out = s->mail;
    return true;
}
int mail_text(int64_t id, char *out, int size)
{
    struct stored *s = stored(id);
    text_copy(out, (size_t)size, s && s->mail.text_is == MAIL_HERE ? s->text : "");
    return (int)strlen(out);
}
bool mail_link(int64_t id, int i, struct mail_link *out)
{
    struct stored *s = stored(id);
    if (!s || i < 0 || i >= s->mail.links) return false;
    *out = s->link[i];
    return true;
}
bool mail_file(int64_t id, int i, struct mail_file *out)
{
    struct stored *s = stored(id);
    if (!s || i < 0 || i >= s->mail.files) return false;
    *out = s->file[i];
    if (out->is == MAIL_COMING) out->percent = 100 - (int)((s->file_at[i] - f.now) * 100 / FILE_MS);
    return true;
}
void mail_file_fetch(int64_t id, int i)
{
    struct stored *s = stored(id);
    if (!s || i < 0 || i >= s->mail.files || s->file[i].is == MAIL_HERE) return;
    s->file[i].is = MAIL_COMING;
    s->file_at[i] = f.now + FILE_MS;
    f.changed = true;
}
void mail_read(int64_t id, bool read)
{
    struct stored *s = stored(id);
    if (!s || s->unread == !read) return;
    s->unread = !read;
    f.changed = true;
}
void mail_move(int64_t id, enum mail_folder folder)
{
    struct stored *s = stored(id);
    if (!s) return;
    if (s->mail.folder == MAIL_TRASH && folder == MAIL_TRASH) *s = f.mails[--f.mail_count];
    else s->mail.folder = folder;
    f.changed = true;
}
void mail_answer(int64_t id, enum mail_reply reply, const char *subject)
{
    (void)subject;
    struct stored *s = stored(id);
    if (!s) return;
    s->mail.invite.reply = reply;
    f.changed = true;
}

// --- writing ---

int64_t mail_draft_new(void) { return ++f.id; }
static int draft(int64_t id)
{
    int i = 0;
    while (i < f.draft_count && f.drafts[i].id != id) ++i;
    return i;
}
bool mail_draft(int64_t id, struct mail_draft *out)
{
    int i = draft(id);
    if (i < f.draft_count) *out = f.drafts[i];
    return i < f.draft_count;
}
void mail_draft_save(const struct mail_draft *d)
{
    int i = draft(d->id);
    if (i == DRAFTS) return;
    if (i == f.draft_count) ++f.draft_count;
    f.drafts[i] = *d;
    f.written[i] = wall_clock(f.now) + i;
    f.send_at[i] = 0;
    f.changed = true;
}
void mail_draft_delete(int64_t id)
{
    int i = draft(id);
    if (i == f.draft_count) return;
    --f.draft_count;
    f.drafts[i] = f.drafts[f.draft_count];
    f.written[i] = f.written[f.draft_count];
    f.send_at[i] = f.send_at[f.draft_count];
    f.changed = true;
}
void mail_send(const struct mail_draft *d)
{
    mail_draft_save(d);
    int i = draft(d->id);
    if (i == f.draft_count) return;
    f.drafts[i].state = MAIL_SENDING;
    f.send_at[i] = f.now + SEND_MS;
}
static void tell(struct mail_event_news news)
{
    if (f.news_count == NEWS) memmove(f.news, f.news + 1, --f.news_count * sizeof *f.news);
    f.news[f.news_count++] = news;
    f.changed = true;
}
static struct stored *add_mail(int64_t from, enum mail_folder folder, int64_t ago, const char *name, const char *address,
                               const char *subject, const char *text)
{
    if (f.mail_count == MAILS) --f.mail_count;
    struct stored *s = &f.mails[f.mail_count++];
    *s = (struct stored){ .text = text };
    s->mail = (struct mail){ .id = ++f.id, .account = from, .folder = folder, .when = wall_clock(f.now) - ago + f.id };
    COPY(s->mail.name, name);
    COPY(s->mail.address, address);
    COPY(s->mail.subject, subject);
    COPY(s->mail.to, folder == MAIL_SENT ? name : account(from)->address);
    return s;
}
static void send_tick(void)
{
    for (int i = 0; i < f.draft_count; ++i) {
        if (!f.send_at[i] || f.now < f.send_at[i]) continue;
        f.send_at[i] = 0;
        if (f.next) {
            f.drafts[i].state = MAIL_FAILED;
            struct mail_event_news failed = { .kind = MAIL_NOT_SENT, .id = f.drafts[i].id };
            COPY(failed.name, f.drafts[i].to);
            COPY(failed.subject, f.drafts[i].subject);
            tell(failed);
            continue;
        }
        static char words[MAIL_WRITE];
        f.sent = f.drafts[i];
        f.was_sent = true;
        COPY(words, f.sent.text);
        add_mail(f.sent.account, MAIL_SENT, 0, f.sent.to, f.sent.to, f.sent.subject, words)->mail.text_is = MAIL_HERE;
        mail_draft_delete(f.sent.id);
        break;
    }
}
int mail_people(const char *start, struct mail_person *out, int max)
{
    static const struct mail_person known[] = {
        { "Anna Berg", "anna@example.com" }, { "Ben Okafor", "ben.okafor@example.org" }, { "Example Dental", "hello@dental.example" },
        { "Mum", "mum@example.com" }, { "Priya Shah", "priya@studio.example" }
    };
    int n = 0;
    for (size_t i = 0; i < sizeof known / sizeof *known; ++i) {
        const char *last = strchr(known[i].name, ' ');
        size_t size = strlen(start);
        bool match = !strncasecmp(known[i].name, start, size) || !strncasecmp(known[i].address, start, size) ||
                     (last && !strncasecmp(last + 1, start, size));
        if (match && n < max) out[n++] = known[i];
    }
    return n;
}

// --- calendars ---

int mail_calendars(struct calendar *out, int max)
{
    int n = 0;
    for (int i = 0; i < f.calendar_count && n < max; ++i)
        if (account(f.calendars[i].account)->calendar) out[n++] = f.calendars[i];
    return n;
}
void mail_calendar_show(int64_t id, bool shown)
{
    for (int i = 0; i < f.calendar_count; ++i) if (f.calendars[i].id == id) f.calendars[i].shown = shown;
    f.changed = true;
}
static bool visible(const struct agenda *e)
{
    for (int i = 0; i < f.calendar_count; ++i)
        if (f.calendars[i].id == e->calendar) return f.calendars[i].shown && account(f.calendars[i].account)->calendar;
    return false;
}
int mail_agenda(int day, int last, struct agenda *out, int max)
{
    int n = 0;
    for (int i = 0; i < f.event_count; ++i) {
        const struct agenda *e = &f.events[i];
        if (e->last < day || e->day > last || !visible(e) || n == max) continue;
        int at = n++;
        for (; at && out[at - 1].start > e->start; --at) out[at] = out[at - 1];
        out[at] = *e;
    }
    return n;
}
bool mail_event(int64_t id, struct agenda *out)
{
    for (int i = 0; i < f.event_count; ++i) if (f.events[i].id == id) return *out = f.events[i], true;
    return false;
}
uint32_t mail_agenda_days(int first)
{
    uint32_t days = 0;
    for (int i = 0; i < f.event_count; ++i)
        for (int day = first; day < first + 31; ++day)
            if (visible(&f.events[i]) && f.events[i].day <= day && f.events[i].last >= day) days |= 1u << (day - first);
    return days;
}
static int64_t reminder_at(const struct agenda *e) { return e->start - e->remind * (int64_t)MINUTE; }
int mail_reminders(int64_t after, int64_t until, struct agenda *out, int max)
{
    int n = 0;
    for (int i = 0; i < f.event_count && n < max; ++i) {
        const struct agenda *e = &f.events[i];
        if (e->remind != MAIL_NO_REMINDER && visible(e) && reminder_at(e) > after && reminder_at(e) <= until) out[n++] = *e;
    }
    return n;
}
int64_t mail_next_reminder(int64_t after)
{
    int64_t next = 0;
    for (int i = 0; i < f.event_count; ++i) {
        const struct agenda *e = &f.events[i];
        if (e->remind == MAIL_NO_REMINDER || !visible(e) || reminder_at(e) <= after || (next && reminder_at(e) >= next)) continue;
        next = reminder_at(e);
    }
    return next;
}
unsigned mail_version(void) { return f.version; }
void mail_event_save(const struct agenda *e)
{
    int i = 0;
    while (i < f.event_count && f.events[i].id != e->id) ++i;
    if (i == AGENDA) return;
    if (i == f.event_count) ++f.event_count;
    f.events[i] = *e;
    if (!e->id) f.events[i].id = ++f.id;
    f.events[i].writable = true;
    f.events[i].repeats = e->repeat > 0;
    f.changed = true;
}
void mail_event_delete(int64_t id)
{
    for (int i = 0; i < f.event_count; ++i) if (f.events[i].id == id) f.events[i] = f.events[--f.event_count];
    f.changed = true;
}
static void add_event(int64_t calendar, int days, int minute, int length, const char *title, const char *place, bool repeats)
{
    int today = when_today(wall_clock(f.now));
    struct agenda *e = &f.events[f.event_count++];
    *e = (struct agenda){ .id = ++f.id, .calendar = calendar, .day = today + days, .last = today + days, .all_day = minute < 0,
                          .repeats = repeats, .writable = true, .remind = minute < 0 ? -1 : 10 };
    e->start = when_moment(e->day, minute < 0 ? 0 : minute);
    e->end = minute < 0 ? when_moment(e->day + 1, 0) : e->start + length * (int64_t)MINUTE;
    COPY(e->title, title);
    COPY(e->place, place);
}

// --- what there is at the start ---

static struct stored *attach(struct stored *s, const char *name, const char *type, int64_t size)
{
    struct mail_file *a = &s->file[s->mail.files++];
    *a = (struct mail_file){ .size = size };
    COPY(a->name, name);
    COPY(a->type, type);
    snprintf(a->path, sizeof a->path, "/sample/%s", name);
    return s;
}
void fake_mail_empty(void)
{
    int64_t now = f.now;
    memset(&f, 0, sizeof f);
    f.now = now;
    f.changed = true;
}
void fake_mail_start(void)
{
    fake_mail_empty();
    f.older = true;
    int64_t a = add_account(MAIL_GOOGLE, "alex@example.com"), b = add_account(MAIL_OUTLOOK, "alex@work.example");
    struct stored *s = add_mail(a, MAIL_INBOX, 9*MINUTE, "Anna Berg", "anna@example.com", "Photos from Sunday",
        "Hi Alex,\n\nhere are the two best ones from the lake. The light was perfect just before the rain came.\n\n"
        "The walk is described in the PDF. It's about 11 km, so let's start early if we do it again with Ben.\n\n"
        "See you on Thursday!\nAnna");
    attach(attach(attach(s, "Lake.jpg", "image/jpeg", 812345), "Boats.jpg", "image/jpeg", 640120), "Lake walk.pdf", "application/pdf", 1403904);
    s->unread = true;
    s = add_mail(b, MAIL_INBOX, 52*MINUTE, "Priya Shah", "priya@studio.example", "Plan for the spring issue",
        "Hello all,\n\nlet's go through the plan for the spring issue and decide who writes what.\n\nPriya");
    s->unread = s->mail.many = true;
    COPY(s->mail.to, "Alex <alex@work.example>, Ben <ben.okafor@example.org>");
    int day = when_today(wall_clock(f.now)) + 2;
    s->mail.invite = (struct mail_invite){ .any = true, .start = when_moment(day, 14*60), .end = when_moment(day, 15*60),
                                           .title = "Plan for the spring issue", .place = "Room 2, second floor" };
    s = add_mail(a, MAIL_INBOX, 3*HOUR, "Example Rail", "tickets@rail.example", "Your booking is confirmed",
        "Thank you for your booking.\n\nManchester to York\nSaturday, 09:15, platform 3\nCoach B, seat 24\n\n"
        "Booking reference: XK7 2PQ\n\nShow your ticket\n\nPlease be at the platform two minutes before departure.");
    s->mail.links = 3;
    s->link[0] = (struct mail_link){ "Show your ticket", "https://rail.example/ticket/XK72PQ" };
    s->link[1] = (struct mail_link){ "Change or cancel", "https://rail.example/change" };
    s->link[2] = (struct mail_link){ "Ask us", "mailto:help%40rail.example?subject=Booking" };
    s->unread = true;
    s = add_mail(a, MAIL_INBOX, 20*HOUR, "Example Dental", "hello@dental.example", "Reminder: check-up in two weeks",
        "Dear Alex,\n\nthis is a reminder of your check-up. Please call us if you can't come.\n\nExample Dental");
    add_mail(a, MAIL_INBOX, 27*HOUR, "Ben Okafor", "ben.okafor@example.org", "Re: Bike on Saturday?",
        "Yes! I'll bring the pump this time.\n\n> Are you free on Saturday?\n> Alex");
    s = add_mail(b, MAIL_INBOX, 50*HOUR, "Studio Accounts", "accounts@studio.example", "Invoice 2026-118",
        "Hello Alex,\n\nplease find the invoice attached.\n\nKind regards\nAccounts");
    attach(s, "Invoice 2026-118.pdf", "application/pdf", 88231);
    add_mail(a, MAIL_INBOX, 75*HOUR, "Mum", "mum@example.com", "Recipe", "Here it is at last. 200 g flour, 3 eggs, half a litre of milk. Wait an hour!");
    add_mail(a, MAIL_INBOX, 120*HOUR, "City Library", "noreply@library.example", "Two books are due soon",
        "These books are due on Friday:\n\nThe Left Hand of Darkness\nA Short History of Nearly Everything\n\nYou can renew them twice.");
    add_mail(a, MAIL_SENT, 28*HOUR, "ben.okafor@example.org", "ben.okafor@example.org", "Bike on Saturday?", "Are you free on Saturday?\nAlex")->mail.text_is = MAIL_HERE;
    add_mail(a, MAIL_ARCHIVE, 500*HOUR, "City Council", "noreply@council.example", "Bin collection dates", "Your new collection day is Wednesday.");
    add_mail(a, MAIL_SPAM, 30*HOUR, "Prize Team", "win@prize.example", "You have been selected", "Click now.");
    int64_t google = f.calendars[0].id, outlook = f.calendars[1].id;
    f.calendars[f.calendar_count++] = (struct calendar){ .id = ++f.id, .account = a, .shown = true, .name = "Bank holidays" };
    add_event(outlook, 0, 9*60 + 30, 15, "Stand-up", "Online", true);
    add_event(google, 0, 18*60 + 30, 90, "Climbing with Ben", "The Depot", false);
    add_event(outlook, 1, 9*60 + 30, 15, "Stand-up", "Online", true);
    add_event(google, 3, -1, 0, "Mum's birthday", "", true);
    add_event(google, 6, 11*60, 45, "Dentist", "14 Market Street", false);
    add_event(outlook, 9, 13*60, 60, "Lunch with Priya", "", false);
}
void fake_mail_arrive(const char *name, const char *subject, const char *text)
{
    if (!f.account_count) return;
    struct stored *s = add_mail(f.accounts[0].id, MAIL_INBOX, 0, name, "someone@example.com", subject, text);
    s->unread = true;
    struct mail_event_news news = { .kind = MAIL_ARRIVED, .count = 1, .id = s->mail.id };
    COPY(news.name, name);
    COPY(news.subject, subject);
    tell(news);
}
void fake_mail_trouble(enum mail_trouble trouble) { f.next = trouble; }
const struct mail_draft *fake_mail_sent(void) { return f.was_sent ? &f.sent : NULL; }
int fake_mail_checks(void) { return f.checks; }

// --- time ---

bool mail_news(struct mail_event_news *out)
{
    if (!f.news_count) return false;
    *out = f.news[0];
    memmove(f.news, f.news + 1, --f.news_count * sizeof *f.news);
    return true;
}
void mail_open(void) {}
bool mail_update(int64_t now)
{
    f.now = now;
    if (f.busy_until && now >= f.busy_until) {
        f.busy_until = 0;
        for (int i = 0; i < f.account_count; ++i) f.accounts[i].trouble = f.next;
        f.changed = true;
    }
    sign_tick();
    send_tick();
    for (int i = 0; i < f.mail_count; ++i) {
        struct stored *s = &f.mails[i];
        if (s->mail.text_is == MAIL_COMING && now >= s->text_at) s->mail.text_is = MAIL_HERE, f.changed = true;
        for (int n = 0; n < s->mail.files; ++n) {
            if (s->file[n].is != MAIL_COMING) continue;
            if (now >= s->file_at[n]) s->file[n].is = MAIL_HERE;
            f.changed = true;
        }
    }
    bool was = f.changed;
    f.version += was;
    f.changed = false;
    return was;
}
int mail_wait(struct pollfd *peer, int timeout, int64_t now)
{
    bool soon = f.busy_until || f.sign.state == MAIL_SIGN_BUSY || f.sign.state == MAIL_SIGN_CODE || f.changed;
    *peer = (struct pollfd){ .fd = -1 };
    (void)now;
    for (int i = 0; i < f.draft_count; ++i) soon |= f.send_at[i] != 0;
    for (int i = 0; i < f.mail_count; ++i) {
        soon |= f.mails[i].mail.text_is == MAIL_COMING;
        for (int n = 0; n < f.mails[i].mail.files; ++n) soon |= f.mails[i].file[n].is == MAIL_COMING;
    }
    return soon && (timeout < 0 || timeout > 200) ? 200 : timeout;
}
