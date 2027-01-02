// The shell's side of mail.h. It reads the service's database, and asks the
// service over D-Bus for everything else. The bus starts that when it's needed.
#define _GNU_SOURCE
#include "bus.h"
#include "home.h"
#include "platform.h"
#include "settings.h"
#include "store.h"
#include "text.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <systemd/sd-bus.h>
#include <unistd.h>

#define DBUS "org.freedesktop.DBus"
#define BUS_PATH "/org/freedesktop/DBus"
enum { RECONNECT = 5000, AGAIN = 15000, NEWS = 4, COMING = 8 };

static struct {
    sd_bus *bus;
    int64_t now, retry_at;
    bool failed, more, changed, busy, known;
    struct store store;
    struct mail_account accounts[MAIL_ACCOUNTS];
    int account_count;
    struct mail_event_news news[NEWS];
    int news_count;
    struct mail_sign_in signing;
    struct { int64_t mail; int file, percent; } coming[COMING]; // File -1 is the text.
    int coming_count;
    int64_t text, text_at;   // The last one that was asked for
    int64_t draft;
    unsigned version;
} l;

// --- what the service says ---

static void look_again(void)
{
    l.store.busy = false;
    if (!l.store.db) store_open(&l.store, MAIL_FOLDER "/mail.db", false);
    struct mail_account now[MAIL_ACCOUNTS] = {0};
    int n = l.store.db ? store_accounts(&l.store, now) : 0;
    if (!l.store.busy) {
        memcpy(l.accounts, now, sizeof now);
        l.account_count = n;
    }
    l.changed = true;
    ++l.version;
}
// Damaged, or made anew. Only the service can mend it.
static void reopen(void)
{
    store_close(&l.store);
    look_again();
}

static int coming(int64_t mail, int file)
{
    int i = 0;
    while (i < l.coming_count && (l.coming[i].mail != mail || l.coming[i].file != file)) ++i;
    return i;
}
static void expect(int64_t mail, int file)
{
    int i = coming(mail, file);
    if (i == COMING) memmove(l.coming, l.coming + 1, (size_t)(i = --l.coming_count) * sizeof *l.coming);
    l.coming[i].mail = mail;
    l.coming[i].file = file;
    l.coming[i].percent = 0;
    if (i == l.coming_count) ++l.coming_count;
    l.changed = true;
}

static int on_changed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)m, (void)data, (void)error;
    if (l.store.damaged) reopen();
    else look_again();
    return 0;
}
static int on_news(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    int kind, count;
    int64_t id;
    const char *name, *subject;
    if (sd_bus_message_read(m, MAIL_NEWS, &kind, &count, &id, &name, &subject) <= 0) return 0;
    if (l.news_count == NEWS) memmove(l.news, l.news + 1, (size_t)--l.news_count * sizeof *l.news);
    struct mail_event_news *n = &l.news[l.news_count++];
    *n = (struct mail_event_news){ .kind = kind, .count = count, .id = id };
    COPY(n->name, name);
    COPY(n->subject, subject);
    l.changed = true;
    return 0;
}
static int on_busy(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    int busy;
    if (sd_bus_message_read(m, "b", &busy) > 0) l.busy = busy;
    l.changed = true;
    return 0;
}
static int on_signing(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    int state;
    const char *code, *url;
    if (sd_bus_message_read(m, MAIL_SIGNING_NOW, &state, &code, &url) <= 0 || l.signing.state == MAIL_SIGN_IDLE) return 0;
    l.signing.state = (enum mail_signing)state;
    COPY(l.signing.code, code);
    COPY(l.signing.url, url);
    l.changed = true;
    return 0;
}
static int on_progress(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    int64_t mail;
    int file, percent;
    if (sd_bus_message_read(m, MAIL_PROGRESS, &mail, &file, &percent) <= 0) return 0;
    int i = coming(mail, file);
    if (i < l.coming_count) l.coming[i].percent = percent, l.changed = true;
    return 0;
}
static int on_done(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    int64_t mail;
    int file;
    if (sd_bus_message_read(m, MAIL_DONE, &mail, &file) <= 0) return 0;
    int i = coming(mail, file);
    if (i < l.coming_count) l.coming[i] = l.coming[--l.coming_count];
    look_again();
    return 0;
}

static void gave_up(void)
{
    l.busy = false;
    l.coming_count = 0;
    if (l.signing.state != MAIL_SIGN_IDLE && l.signing.state < MAIL_SIGN_DONE) l.signing = (struct mail_sign_in){ .state = MAIL_SIGN_REFUSED };
    l.changed = true;
}
// It ends by itself when it has nothing to do, and then nothing is missing.
static int on_owner(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *name, *old, *new;
    if (sd_bus_message_read(m, "sss", &name, &old, &new) > 0 && !*new) gave_up();
    else reopen();
    return 0;
}
static int installed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    if (sd_bus_message_is_method_error(m, NULL)) l.failed = true;
    return 0;
}
static int answered(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    if (sd_bus_message_is_method_error(m, NULL)) gave_up();
    return 0;
}

static bool connect(void)
{
#define FROM(name, path, member) "type='signal',sender='" name "',interface='" name "',path='" path "',member='" member "'"
    static const struct { const char *match; sd_bus_message_handler_t handler; } matches[] = {
        { FROM(MAIL_BUS, MAIL_BUS_PATH, "Changed"), on_changed }, { FROM(MAIL_BUS, MAIL_BUS_PATH, "News"), on_news },
        { FROM(MAIL_BUS, MAIL_BUS_PATH, "Busy"), on_busy }, { FROM(MAIL_BUS, MAIL_BUS_PATH, "Signing"), on_signing },
        { FROM(MAIL_BUS, MAIL_BUS_PATH, "Progress"), on_progress }, { FROM(MAIL_BUS, MAIL_BUS_PATH, "Done"), on_done },
        { FROM(DBUS, BUS_PATH, "NameOwnerChanged") ",arg0='" MAIL_BUS "'", on_owner },
    };
    if (sd_bus_open_system(&l.bus) < 0 || sd_bus_set_method_call_timeout(l.bus, 30000000) < 0) return false;
    for (size_t i = 0; i < sizeof matches / sizeof *matches; ++i)
        if (sd_bus_add_match_async(l.bus, NULL, matches[i].match, matches[i].handler, installed, NULL) < 0) return false;
    return true;
}
static void disconnect(void)
{
    l.bus = sd_bus_close_unref(l.bus);
    l.failed = l.more = false;
    l.retry_at = l.now + RECONNECT;
    gave_up();
}

#define TELL(member, types, ...) do { \
        if (!l.bus || sd_bus_call_method_async(l.bus, NULL, MAIL_BUS, MAIL_BUS_PATH, MAIL_BUS, member, answered, NULL, types, __VA_ARGS__) < 0) gave_up(); \
    } while (0)

// --- the shell's side ---

void mail_open(void) { look_again(); }
unsigned mail_version(void) { return l.version; }

bool mail_update(int64_t now)
{
    l.now = now;
    if (!l.bus && now >= l.retry_at && !connect()) disconnect();
    l.more = l.bus;
    for (int i = 0; i < 16 && l.more; ++i) {
        int r = sd_bus_process(l.bus, NULL);
        if (l.failed || (r < 0 && r != -EINTR)) disconnect();
        if (r <= 0) l.more = false;
    }
    // The service was writing. A list or a reminder may be missing since.
    if (l.store.busy) look_again();
    bool changed = l.changed;
    l.changed = false;
    return changed;
}

static int sooner(int timeout, int64_t until, int64_t now)
{
    int64_t left = until > now ? until - now : 0;
    if (left > INT_MAX) left = INT_MAX;
    return timeout < 0 || left < timeout ? (int)left : timeout;
}
int mail_wait(struct pollfd *peer, int timeout, int64_t now)
{
    *peer = (struct pollfd){ .fd = -1 };
    if (l.more || l.changed) return 0;
    if (l.store.busy) timeout = sooner(timeout, now + 300, now);
    if (!l.bus) return sooner(timeout, l.retry_at, now);
    uint64_t until;
    int fd = sd_bus_get_fd(l.bus), events = sd_bus_get_events(l.bus);
    if (fd < 0 || events < 0 || sd_bus_get_timeout(l.bus, &until) < 0) return disconnect(), 0;
    *peer = (struct pollfd){ .fd = fd, .events = (short)events };
    return until == UINT64_MAX ? timeout : sooner(timeout, (int64_t)(until + 999) / 1000, now);
}

int mail_accounts(struct mail_account out[MAIL_ACCOUNTS])
{
    memcpy(out, l.accounts, sizeof l.accounts);
    return l.account_count;
}
void mail_account_save(const struct mail_account *a) { TELL("AccountSave", MAIL_ACCOUNT_ALL, a->id, a->name, (int)a->mail, (int)a->calendar); }
void mail_account_remove(int64_t id) { TELL("AccountRemove", "x", id); }

struct mail_sign_in mail_signing(void) { return l.signing; }
void mail_sign_in(enum mail_kind kind, const char *address, const char *password, const struct mail_servers *servers)
{
    static const struct mail_servers none;
    if (!servers) servers = &none;
    l.signing = (struct mail_sign_in){ .state = MAIL_SIGN_BUSY };
    l.changed = true;
    TELL("SignIn", MAIL_SIGN_IN_WITH, (int)kind, address, password, servers->imap, servers->smtp, servers->user);
}
void mail_sign_stop(void)
{
    bool going = l.signing.state == MAIL_SIGN_BUSY || l.signing.state == MAIL_SIGN_CODE;
    l.signing = (struct mail_sign_in){0};
    if (going) TELL("SignStop", "", NULL);
}

int mail_count(int64_t account, enum mail_folder folder) { return store_count(&l.store, account, folder); }
int mail_heads(int64_t account, enum mail_folder folder, int first, struct mail_head *out, int max) { return store_heads(&l.store, account, folder, first, out, max); }
int mail_unread(int64_t account) { return store_unread(&l.store, account); }
bool mail_older(int64_t account, enum mail_folder folder) { return store_older(&l.store, account, folder); }
bool mail_busy(void) { return l.busy; }
enum mail_trouble mail_trouble(int64_t account)
{
    for (int i = 0; i < l.account_count; ++i)
        if ((!account || l.accounts[i].id == account) && l.accounts[i].trouble != MAIL_FINE) return l.accounts[i].trouble;
    return MAIL_FINE;
}
static const char *zone_rule(void) { return home_zone_rule(setting(SET_time_zone)); }
static const char *zone_name(void) { return home_zone_name(setting(SET_time_zone)); }
void mail_check(int64_t account, enum mail_folder folder)
{
    l.busy = l.changed = true;
    TELL("Check", MAIL_CHECK, account, (int)folder, zone_rule(), zone_name());
}
void mail_fetch_older(int64_t account, enum mail_folder folder)
{
    l.busy = l.changed = true;
    TELL("Older", MAIL_OLDER, account, (int)folder);
}

bool mail_get(int64_t id, struct mail *out)
{
    if (!store_mail(&l.store, id, out)) return false;
    if (out->text_is == MAIL_HERE) return true;
    // One that failed is tried again when it's opened once more, but not at every look.
    if (coming(id, -1) == l.coming_count && (l.text != id || (out->text_is == MAIL_GONE && l.now > l.text_at + AGAIN))) {
        l.text = id;
        l.text_at = l.now;
        expect(id, -1);
        TELL("Text", "x", id);
    }
    if (coming(id, -1) < l.coming_count) out->text_is = MAIL_COMING;
    else if (out->text_is == MAIL_AWAY) out->text_is = MAIL_GONE;
    return true;
}
int mail_text(int64_t id, char *out, int size) { return store_mail_text(&l.store, id, out, size); }
bool mail_link(int64_t id, int i, struct mail_link *out) { return store_link(&l.store, id, i, out); }
bool mail_file(int64_t id, int i, struct mail_file *out)
{
    if (!store_file(&l.store, id, i, out)) return false;
    int c = coming(id, i);
    if (out->is != MAIL_HERE && c < l.coming_count) out->is = MAIL_COMING, out->percent = l.coming[c].percent;
    return true;
}
void mail_file_fetch(int64_t id, int i)
{
    expect(id, i);
    TELL("File", MAIL_ITEM, id, i);
}
void mail_read(int64_t id, bool read) { TELL("Read", MAIL_ITEM, id, (int)read); }
void mail_move(int64_t id, enum mail_folder folder) { TELL("Move", MAIL_ITEM, id, (int)folder); }
void mail_answer(int64_t id, enum mail_reply reply, const char *subject) { TELL("Answer", MAIL_ANSWER_OF, id, (int)reply, subject); }

int64_t mail_draft_new(void)
{
    int64_t wall = wall_clock(l.now);
    return l.draft = wall > l.draft ? wall : l.draft + 1;
}
bool mail_draft(int64_t id, struct mail_draft *out) { return store_draft(&l.store, id, out); }
static void tell_draft(const struct mail_draft *d, bool send)
{
    // Only what the owner chose is opened for the service: the name of a saved draft's file comes from there.
    // Saved first, so that the file has a draft to belong to. Sending comes after both.
    bool own = d->picked && *d->file && strncmp(d->file, MAIL_FOLDER "/", sizeof MAIL_FOLDER);
    int fd = own ? open(d->file, O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK) : -1;
    if (!send || fd >= 0) TELL("Draft", MAIL_DRAFT_ALL, d->id, d->account, d->about, (int)d->how, 0, d->to, d->subject, d->text, d->file);
    if (fd >= 0) {
        TELL("Attach", MAIL_ATTACH, d->id, fd);
        close(fd); // The message has one of its own.
    }
    if (send) TELL("Draft", MAIL_DRAFT_ALL, d->id, d->account, d->about, (int)d->how, 1, d->to, d->subject, d->text, d->file);
}
void mail_draft_save(const struct mail_draft *d) { tell_draft(d, false); }
void mail_send(const struct mail_draft *d) { tell_draft(d, true); }
void mail_draft_delete(int64_t id) { TELL("DraftDelete", "x", id); }
int mail_people(const char *start, struct mail_person *out, int max) { return store_people(&l.store, start, out, max); }

int mail_calendars(struct calendar *out, int max) { return store_calendars(&l.store, out, max); }
void mail_calendar_show(int64_t id, bool shown) { TELL("CalendarShow", "xb", id, (int)shown); }
int mail_agenda(int day, int last, struct agenda *out, int max) { return l.account_count ? store_agenda(&l.store, day, last, out, max) : 0; }
bool mail_event(int64_t id, struct agenda *out) { return store_event(&l.store, id, out); }
uint32_t mail_agenda_days(int first) { return l.account_count ? store_agenda_days(&l.store, first) : 0; }
int mail_reminders(int64_t after, int64_t until, struct agenda *out, int max) { return l.account_count ? store_reminders(&l.store, after, until, out, max) : 0; }
int64_t mail_next_reminder(int64_t after) { return l.account_count ? store_next_reminder(&l.store, after) : 0; }
void mail_event_save(const struct agenda *e)
{
    TELL("EventSave", MAIL_EVENT_ALL, e->id, e->calendar, e->start, e->end, e->day, e->last, (int)e->all_day, e->repeat, e->remind, e->title, e->place, zone_rule(), zone_name());
}
void mail_event_delete(int64_t id) { TELL("EventDelete", "x", id); }

bool mail_news(struct mail_event_news *out)
{
    if (!l.news_count) return false;
    *out = *l.news;
    memmove(l.news, l.news + 1, (size_t)--l.news_count * sizeof *l.news);
    return true;
}
