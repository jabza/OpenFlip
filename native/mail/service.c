// The mail service. It runs when the shell wants something, and ends by itself
// once there's nothing left to do. What the owner does is saved at once on this
// thread. Everything that needs the network waits its turn on the other one.
#define _GNU_SOURCE
#include "bus.h"
#include "change.h"
#include "find.h"
#include "sync.h"
#include "text.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <systemd/sd-bus.h>
#include <systemd/sd-event.h>
#include <time.h>
#include <unistd.h>

#ifndef MAIL_IDLE
#define MAIL_IDLE 60    // Seconds. Long enough to read a mail and answer it over the same line.
#endif
#define DEVICE "org.openflip.Device1"
enum { JOBS = 40, NEWS = 8, AHEAD = 10, AHEAD_MOST = 50000 };

// In the order that they are done. Somebody is waiting for the first ones.
enum kind { JOB_SIGN, JOB_SEND, JOB_TEXT, JOB_FILE, JOB_OLDER, JOB_FOLDER, JOB_CHECK, JOB_CHANGES, JOB_CALENDARS, JOB_AHEAD };
struct job { enum kind kind; int64_t a; int b; };
struct wish { enum mail_kind kind; char address[MAIL_ADDRESS], password[256]; struct mail_servers servers; };
struct step { int64_t mail; int file, percent; bool done; };

static struct {
    // Between the two threads
    pthread_mutex_t lock;
    pthread_cond_t more;
    struct job jobs[JOBS], now;
    int count;
    bool working, ending, changed, stop_signing;
    struct wish wish;
    struct ics_zone zone;
    struct mail_event_news news[NEWS];
    int news_count;
    struct step steps[NEWS];
    int step_count;
    struct mail_sign_in signing;
    bool signing_changed;
    int tell;                      // An eventfd. The worker has something to say.

    // Of the first thread
    struct store store;
    sd_bus *bus;
    sd_event *event;
    sd_event_source *idle;
    bool busy, leaving;
    int awake;                     // Keeps the phone from falling asleep
    sd_bus_slot *holding;

    // Of the worker
    struct store own;
    struct sync sync;
    int ahead;
} m = { .lock = PTHREAD_MUTEX_INITIALIZER, .more = PTHREAD_COND_INITIALIZER, .awake = -1, .sync = { .folder = -1 } };

static void poke(void)
{
    uint64_t one = 1;
    (void)!write(m.tell, &one, sizeof one);
}

static void want(enum kind kind, int64_t a, int b)
{
    pthread_mutex_lock(&m.lock);
    bool known = false;
    for (int i = 0; i < m.count; ++i) known |= m.jobs[i].kind == kind && m.jobs[i].a == a && m.jobs[i].b == b;
    if (!known && m.count < JOBS) m.jobs[m.count++] = (struct job){ kind, a, b };
    pthread_cond_signal(&m.more);
    pthread_mutex_unlock(&m.lock);
}

// --- the worker ---

static void changed(void *ctx)
{
    (void)ctx;
    pthread_mutex_lock(&m.lock);
    m.changed = true;
    pthread_mutex_unlock(&m.lock);
    poke();
}
static void stepped(int64_t mail, int file, int percent, bool done)
{
    pthread_mutex_lock(&m.lock);
    int i = 0;
    while (i < m.step_count && (m.steps[i].mail != mail || m.steps[i].file != file)) ++i;
    if (i == NEWS) i = NEWS - 1;
    m.steps[i] = (struct step){ mail, file, percent, done };
    if (i == m.step_count) ++m.step_count;
    pthread_mutex_unlock(&m.lock);
    poke();
}
static void progress(void *ctx, int64_t mail, int file, int percent) { (void)ctx, stepped(mail, file, percent, false); }
static void tell_news(const struct mail_event_news *n)
{
    pthread_mutex_lock(&m.lock);
    if (m.news_count < NEWS) m.news[m.news_count++] = *n;
    pthread_mutex_unlock(&m.lock);
    poke();
}
static void tell_signing(enum mail_signing state)
{
    pthread_mutex_lock(&m.lock);
    if (!m.stop_signing) m.signing = (struct mail_sign_in){ .state = state };
    m.signing_changed = true;
    pthread_mutex_unlock(&m.lock);
    poke();
}

static void note_trouble(int64_t account, enum mail_trouble why)
{
    store_run(&m.own, "UPDATE accounts SET trouble=?1 WHERE id=?2 AND trouble!=?1", "ii", (int64_t)why, account);
}

static void send_draft(int64_t id)
{
    int64_t account = store_number(&m.own, 0, "SELECT account FROM drafts WHERE id=? AND state=2", "i", id);
    if (!account || !sync_account(&m.sync, account)) return;
    enum mail_trouble why = sync_send(&m.sync, id);
    if (why == MAIL_SIGN_IN) note_trouble(account, why);
    struct mail_draft *d = malloc(sizeof *d);
    if (d && store_draft(&m.own, id, d) && d->state == MAIL_FAILED) {
        struct mail_event_news n = { .kind = MAIL_NOT_SENT, .count = 1, .id = id };
        char address[MAIL_ADDRESS];
        if (mime_address(d->to, 0, n.name, sizeof n.name, address, sizeof address) && !*n.name) COPY(n.name, address);
        COPY(n.subject, d->subject);
        tell_news(&n);
    }
    free(d);
}
static void send_waiting(int64_t account)
{
    for (int64_t last = 0, id; (id = store_number(&m.own, 0, "SELECT min(id) FROM drafts WHERE account=? AND state=2 AND id>?", "ii", account, last)); last = id) send_draft(id);
}

// One account's part of a check
static void check_account(int64_t id, enum mail_folder folder, bool all)
{
    if (!sync_account(&m.sync, id)) return;
    bool mail = store_number(&m.own, 0, "SELECT mail FROM accounts WHERE id=?", "i", id), calendar = store_number(&m.own, 0, "SELECT calendar FROM accounts WHERE id=?", "i", id);
    enum mail_trouble why = MAIL_FINE;
    if (mail) {
        why = sync_folder(&m.sync, folder);
        note_trouble(id, why);
        changed(NULL);
        if (m.sync.arrived) {
            struct mail newest;
            struct mail_event_news n = { .kind = MAIL_ARRIVED, .count = m.sync.arrived, .id = m.sync.newest };
            if (store_mail(&m.own, n.id, &newest)) {
                COPY(n.name, *newest.name ? newest.name : newest.address);
                COPY(n.subject, newest.subject);
            }
            tell_news(&n);
        }
        if (folder == MAIL_INBOX && why == MAIL_FINE) m.ahead = AHEAD, want(JOB_AHEAD, id, 0);
    }
    if (calendar && all && why != MAIL_OFFLINE) {
        enum mail_trouble there = sync_calendars(&m.sync);
        store_run(&m.own, "UPDATE accounts SET calendar_trouble=?1 WHERE id=?2 AND calendar_trouble!=?1", "ii", (int64_t)there, id);
        // Without mail there's nobody else to say so.
        if (!mail) note_trouble(id, there);
        changed(NULL);
    }
    if (why == MAIL_FINE) send_waiting(id);
}

static int accounts(int64_t ids[MAIL_ACCOUNTS], int64_t only)
{
    sqlite3_stmt *q = store_ask(&m.own, "SELECT id FROM accounts WHERE ?1=0 OR id=?1 ORDER BY id", "i", only);
    int n = 0;
    while (n < MAIL_ACCOUNTS && store_row(q)) ids[n++] = sqlite3_column_int64(q, 0);
    store_done(&m.own, q);
    return n;
}

static void sign_in(void)
{
    struct wish w;
    pthread_mutex_lock(&m.lock);
    w = m.wish;
    explicit_bzero(&m.wish, sizeof m.wish);
    pthread_mutex_unlock(&m.lock);
    if (w.kind == MAIL_OUTLOOK) return tell_signing(MAIL_SIGN_UNAVAILABLE);
    char dav[256] = "";
    enum mail_trouble why = MAIL_FINE;
    if (w.kind == MAIL_GOOGLE) {
        w.servers = (struct mail_servers){ .imap = "imap.gmail.com", .smtp = "smtp.gmail.com" };
        COPY(w.servers.user, w.address);
        snprintf(dav, sizeof dav, "https://www.google.com/calendar/dav/%s/user/", w.address);
#ifdef MAIL_TEST
        if (getenv("OPENFLIP_MAIL_SERVERS")) sscanf(getenv("OPENFLIP_MAIL_SERVERS"), "%63s %63s %255s", w.servers.imap, w.servers.smtp, dav);
#endif
    } else if (!*w.servers.imap || !*w.servers.smtp) why = find_servers(&m.sync.web, w.address, &w.servers);
    if (!*w.servers.user) COPY(w.servers.user, w.address);
    if (why == MAIL_REFUSED) return explicit_bzero(&w, sizeof w), tell_signing(MAIL_SIGN_SERVERS);
    if (why == MAIL_FINE) {
        sync_close(&m.sync);
        m.sync.account = 0;
        COPY(m.sync.address, w.address);
        COPY(m.sync.user, w.servers.user);
        COPY(m.sync.server, w.servers.imap);
        COPY(m.sync.smtp, w.servers.smtp);
        COPY(m.sync.secret, w.password);
        why = sync_try(&m.sync);
        sync_close(&m.sync);
    }
    pthread_mutex_lock(&m.lock);
    bool stopped = m.stop_signing;
    pthread_mutex_unlock(&m.lock);
    int64_t id = 0;
    if (why == MAIL_FINE && !stopped) {
        store_run(&m.own, "INSERT INTO accounts(kind, address, user, imap, smtp, dav) VALUES(?1,?2,?3,?4,?5,?6)"
                          " ON CONFLICT(address) DO UPDATE SET kind=?1, user=?3, imap=?4, smtp=?5, dav=?6, home='', trouble=0", "isssss",
                  (int64_t)w.kind, w.address, w.servers.user, w.servers.imap, w.servers.smtp, dav);
        id = store_number(&m.own, 0, "SELECT id FROM accounts WHERE address=?", "s", w.address);
        if (!id || !sync_secret_save(id, w.password)) why = MAIL_FULL;
    }
    explicit_bzero(&w, sizeof w);
    explicit_bzero(m.sync.secret, sizeof m.sync.secret);
    tell_signing(why == MAIL_FINE ? MAIL_SIGN_DONE : why == MAIL_OFFLINE ? MAIL_SIGN_OFFLINE : why == MAIL_SIGN_IN ? MAIL_SIGN_WRONG : MAIL_SIGN_REFUSED);
    if (id) {
        changed(NULL);
        want(JOB_CHECK, id, MAIL_INBOX);
    }
}

// Texts of the newest mails, so that they open at once. One at a time, since
// somebody may want something else in between.
static void look_ahead(int64_t account)
{
    int64_t mail = m.ahead-- <= 0 ? 0 : store_number(&m.own, 0, "SELECT id FROM (SELECT id, text_is, time FROM mails WHERE account=?1 AND role=0 ORDER BY time DESC LIMIT 20) n"
        " WHERE text_is=0 AND (SELECT sum(size) FROM sources WHERE mail=n.id AND what!=1)<?2 ORDER BY time DESC LIMIT 1", "ii", account, (int64_t)AHEAD_MOST);
    if (!mail || !sync_account(&m.sync, account) || sync_text(&m.sync, mail) != MAIL_FINE) return;
    want(JOB_AHEAD, account, 0);
}

static void work_on(const struct job *j)
{
    int64_t ids[MAIL_ACCOUNTS], of;
    int n;
    switch (j->kind) {
    case JOB_SIGN: sign_in(); break;
    case JOB_SEND:
        send_draft(j->a);
        break;
    case JOB_TEXT: case JOB_FILE:
        of = store_number(&m.own, 0, "SELECT account FROM mails WHERE id=?", "i", j->a);
        if (of && sync_account(&m.sync, of)) j->kind == JOB_TEXT ? sync_text(&m.sync, j->a) : sync_file(&m.sync, j->a, j->b);
        stepped(j->a, j->kind == JOB_TEXT ? -1 : j->b, 100, true);
        break;
    case JOB_OLDER:
        n = accounts(ids, j->a);
        for (int i = 0; i < n; ++i)
            if (sync_account(&m.sync, ids[i]) && store_older(&m.own, ids[i], (enum mail_folder)j->b)) note_trouble(ids[i], sync_older(&m.sync, (enum mail_folder)j->b));
        break;
    case JOB_FOLDER: case JOB_CHECK:
        n = accounts(ids, j->a);
        for (int i = 0; i < n; ++i) check_account(ids[i], (enum mail_folder)j->b, j->kind == JOB_CHECK);
        if (j->kind == JOB_CHECK) change_sweep(&m.own);
        break;
    case JOB_CHANGES:
        if (sync_account(&m.sync, j->a)) sync_ops(&m.sync);
        break;
    case JOB_CALENDARS:
        if (sync_account(&m.sync, j->a)) {
            sync_calendars(&m.sync);
            send_waiting(j->a);
        }
        break;
    case JOB_AHEAD: look_ahead(j->a); break;
    }
}

static void pause_store(void *ctx) { store_pause(ctx); }
static void *work(void *ctx)
{
    (void)ctx;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    store_open(&m.own, MAIL_FOLDER "/mail.db", true);
    m.sync.store = &m.own;
    m.sync.changed = changed;
    m.sync.progress = progress;
    wire_waits = pause_store;
    wire_waits_ctx = &m.own;
    struct ics_zone zone = {0};
    pthread_mutex_lock(&m.lock);
    while (!m.ending) {
        if (!m.count) {
            m.working = false;
            poke();
            pthread_cond_wait(&m.more, &m.lock);
            continue;
        }
        int next = 0;
        for (int i = 1; i < m.count; ++i) if (m.jobs[i].kind < m.jobs[next].kind) next = i;
        m.now = m.jobs[next];
        memmove(m.jobs + next, m.jobs + next + 1, (size_t)(--m.count - next) * sizeof *m.jobs);
        m.working = true;
        // Nothing else here reads the environment while this thread is between two jobs.
        bool moved = *m.zone.rule && strcmp(zone.rule, m.zone.rule);
        zone = m.zone;
        pthread_mutex_unlock(&m.lock);
        if (moved) {
            setenv("TZ", zone.rule, 1);
            tzset();
        }
        poke();
        work_on(&m.now);
        changed(NULL);
        pthread_mutex_lock(&m.lock);
    }
    pthread_mutex_unlock(&m.lock);
    sync_close(&m.sync);
    store_close(&m.own);
    return NULL;
}

// --- D-Bus ---

static void signal_changed(void) { sd_bus_emit_signal(m.bus, MAIL_BUS_PATH, MAIL_BUS, "Changed", ""); }

static int held(sd_bus_message *r, void *ctx, sd_bus_error *error)
{
    (void)ctx, (void)error;
    int fd;
    m.holding = sd_bus_slot_unref(m.holding);
    if (!sd_bus_message_is_method_error(r, NULL) && sd_bus_message_read(r, "h", &fd) > 0) m.awake = fcntl(fd, F_DUPFD_CLOEXEC, 3);
    return 0;
}
// The phone stays awake until the mail is here.
static void hold(bool on)
{
    m.holding = sd_bus_slot_unref(m.holding);
    if (m.awake >= 0) close(m.awake);
    m.awake = -1;
    if (on) sd_bus_call_method_async(m.bus, &m.holding, DEVICE, "/org/openflip/Device1", DEVICE, "Inhibit", held, NULL, "s", "mail");
}

static void rest(void)
{
    uint64_t now = 0;
    sd_event_now(m.event, CLOCK_MONOTONIC, &now);
    sd_event_source_set_time(m.idle, now + MAIL_IDLE * 1000000ULL);
    sd_event_source_set_enabled(m.idle, SD_EVENT_ONESHOT);
}

// What the worker had to say
static int heard(sd_event_source *source, int fd, uint32_t events, void *ctx)
{
    (void)source, (void)events, (void)ctx;
    uint64_t times;
    (void)!read(fd, &times, sizeof times);
    struct mail_event_news news[NEWS];
    struct step steps[NEWS];
    pthread_mutex_lock(&m.lock);
    int news_count = m.news_count, step_count = m.step_count;
    memcpy(news, m.news, sizeof news);
    memcpy(steps, m.steps, sizeof steps);
    bool now_changed = m.changed, signing = m.signing_changed, working = m.working || m.count;
    bool checking = m.working && (m.now.kind == JOB_CHECK || m.now.kind == JOB_FOLDER || m.now.kind == JOB_OLDER);
    for (int i = 0; i < m.count; ++i) checking |= m.jobs[i].kind == JOB_CHECK || m.jobs[i].kind == JOB_FOLDER || m.jobs[i].kind == JOB_OLDER;
    struct mail_sign_in sign = m.signing;
    m.news_count = m.step_count = 0;
    m.changed = m.signing_changed = false;
    pthread_mutex_unlock(&m.lock);
    if (now_changed) signal_changed();
    for (int i = 0; i < step_count; ++i) {
        if (steps[i].done) sd_bus_emit_signal(m.bus, MAIL_BUS_PATH, MAIL_BUS, "Done", MAIL_DONE, steps[i].mail, steps[i].file);
        else sd_bus_emit_signal(m.bus, MAIL_BUS_PATH, MAIL_BUS, "Progress", MAIL_PROGRESS, steps[i].mail, steps[i].file, steps[i].percent);
    }
    if (signing) sd_bus_emit_signal(m.bus, MAIL_BUS_PATH, MAIL_BUS, "Signing", MAIL_SIGNING_NOW, (int)sign.state, sign.code, sign.url);
    for (int i = 0; i < news_count; ++i)
        sd_bus_emit_signal(m.bus, MAIL_BUS_PATH, MAIL_BUS, "News", MAIL_NEWS, (int)news[i].kind, news[i].count, news[i].id, news[i].name, news[i].subject);
    if (checking != m.busy) sd_bus_emit_signal(m.bus, MAIL_BUS_PATH, MAIL_BUS, "Busy", "b", m.busy = checking);
    if (working != (m.awake >= 0 || m.holding)) hold(working);
    if (!working) rest();
    return 0;
}

// The policy lets only root call. This looks once more.
static bool allowed(sd_bus_message *call)
{
    sd_bus_creds *who = NULL;
    uid_t uid = (uid_t)-1;
    bool good = sd_bus_query_sender_creds(call, SD_BUS_CREDS_EUID, &who) >= 0 && sd_bus_creds_get_euid(who, &uid) >= 0;
    sd_bus_creds_unref(who);
#ifdef MAIL_TEST
    if (uid == getuid()) return true;
#endif
    return good && uid == 0;
}

#define METHOD(name) static int name(sd_bus_message *call, void *ctx, sd_bus_error *error)
#define BEGIN (void)ctx, (void)error; if (!allowed(call)) return -EACCES
#define READ(...) do { int r_ = sd_bus_message_read(call, __VA_ARGS__); if (r_ < 0) return r_; } while (0)
// Saved, and the screens may look again.
static int saved(sd_bus_message *call)
{
    signal_changed();
    rest();
    return sd_bus_reply_method_return(call, "");
}
static int queued(sd_bus_message *call) { poke(); return sd_bus_reply_method_return(call, ""); }

static void take_zone(const char *rule, const char *name)
{
    pthread_mutex_lock(&m.lock);
    COPY(m.zone.rule, rule);
    COPY(m.zone.name, name);
    pthread_mutex_unlock(&m.lock);
}
METHOD(check)
{
    BEGIN;
    int64_t account;
    int folder;
    const char *rule, *name;
    READ(MAIL_CHECK, &account, &folder, &rule, &name);
    take_zone(rule, name);
    if (folder < 0 || folder >= MAIL_FOLDERS) return -EINVAL;
    want(folder == MAIL_INBOX ? JOB_CHECK : JOB_FOLDER, account, folder);
    return queued(call);
}
METHOD(older)
{
    BEGIN;
    int64_t account;
    int folder;
    READ(MAIL_OLDER, &account, &folder);
    want(JOB_OLDER, account, folder);
    return queued(call);
}
METHOD(text)
{
    BEGIN;
    int64_t mail;
    READ("x", &mail);
    want(JOB_TEXT, mail, 0);
    return queued(call);
}
METHOD(file)
{
    BEGIN;
    int64_t mail;
    int n;
    READ(MAIL_ITEM, &mail, &n);
    want(JOB_FILE, mail, n);
    return queued(call);
}
static int64_t account_of(int64_t mail) { return store_number(&m.store, 0, "SELECT account FROM mails WHERE id=?", "i", mail); }
METHOD(mark)
{
    BEGIN;
    int64_t mail;
    int read;
    READ(MAIL_ITEM, &mail, &read);
    change_read(&m.store, mail, read);
    want(JOB_CHANGES, account_of(mail), 0);
    return saved(call);
}
METHOD(move)
{
    BEGIN;
    int64_t mail;
    int folder;
    READ(MAIL_ITEM, &mail, &folder);
    change_move(&m.store, mail, (enum mail_folder)folder);
    want(JOB_CHANGES, account_of(mail), 0);
    return saved(call);
}
METHOD(answer)
{
    BEGIN;
    int64_t mail;
    int reply;
    const char *subject;
    READ(MAIL_ANSWER_OF, &mail, &reply, &subject);
    if (!sync_answer(&m.store, mail, (enum mail_reply)reply, subject)) return -EINVAL;
    want(JOB_CALENDARS, account_of(mail), 0);
    return saved(call);
}
METHOD(draft_save)
{
    BEGIN;
    struct mail_draft d = {0};
    const char *to, *subject, *words, *path;
    int how, send;
    READ(MAIL_DRAFT_ALL, &d.id, &d.account, &d.about, &how, &send, &to, &subject, &words, &path);
    if (!d.id) return -EINVAL;
    d.how = (enum mail_how)how;
    COPY(d.to, to);
    COPY(d.subject, subject);
    COPY(d.text, words);
    COPY(d.file, path);
    change_draft(&m.store, &d, send);
    if (send) want(JOB_SEND, d.id, 0);
    return saved(call);
}
METHOD(attach)
{
    BEGIN;
    int64_t draft;
    int fd;
    READ(MAIL_ATTACH, &draft, &fd);
    return change_attach(&m.store, draft, fd) ? sd_bus_reply_method_return(call, "") : -EIO;
}
METHOD(draft_delete)
{
    BEGIN;
    int64_t draft;
    READ("x", &draft);
    change_draft_delete(&m.store, draft);
    return saved(call);
}
METHOD(account_save)
{
    BEGIN;
    struct mail_account a = {0};
    const char *name;
    int mail, calendar;
    READ(MAIL_ACCOUNT_ALL, &a.id, &name, &mail, &calendar);
    COPY(a.name, name);
    a.mail = mail;
    a.calendar = calendar;
    change_account(&m.store, &a);
    want(JOB_CHECK, a.id, MAIL_INBOX);
    return saved(call);
}
METHOD(account_remove)
{
    BEGIN;
    int64_t id;
    READ("x", &id);
    change_account_remove(&m.store, id);
    want(JOB_CHECK, -1, MAIL_INBOX); // Of no account. It cleans up.
    return saved(call);
}
METHOD(sign)
{
    BEGIN;
    int kind;
    const char *address, *password, *imap, *smtp, *user;
    READ(MAIL_SIGN_IN_WITH, &kind, &address, &password, &imap, &smtp, &user);
    pthread_mutex_lock(&m.lock);
    m.wish.kind = (enum mail_kind)kind;
    COPY(m.wish.address, address);
    COPY(m.wish.password, password);
    COPY(m.wish.servers.imap, imap);
    COPY(m.wish.servers.smtp, smtp);
    COPY(m.wish.servers.user, user);
    m.stop_signing = false;
    m.signing = (struct mail_sign_in){ .state = MAIL_SIGN_BUSY };
    pthread_mutex_unlock(&m.lock);
    want(JOB_SIGN, 0, 0);
    return queued(call);
}
METHOD(sign_stop)
{
    BEGIN;
    pthread_mutex_lock(&m.lock);
    m.stop_signing = true;
    m.signing = (struct mail_sign_in){0};
    explicit_bzero(&m.wish, sizeof m.wish);
    pthread_mutex_unlock(&m.lock);
    return sd_bus_reply_method_return(call, "");
}
METHOD(calendar_show)
{
    BEGIN;
    int64_t id;
    int shown;
    READ("xb", &id, &shown);
    store_run(&m.store, "UPDATE calendars SET shown=? WHERE id=?", "ii", (int64_t)shown, id);
    if (shown) want(JOB_CALENDARS, store_number(&m.store, 0, "SELECT account FROM calendars WHERE id=?", "i", id), 0);
    return saved(call);
}
METHOD(event_save)
{
    BEGIN;
    struct agenda e = {0};
    const char *title, *place, *rule, *name;
    int day, last, all_day;
    READ(MAIL_EVENT_ALL, &e.id, &e.calendar, &e.start, &e.end, &day, &last, &all_day, &e.repeat, &e.remind, &title, &place, &rule, &name);
    e.day = day;
    e.last = last;
    e.all_day = all_day;
    COPY(e.title, title);
    COPY(e.place, place);
    struct ics_zone zone;
    COPY(zone.rule, rule);
    COPY(zone.name, name);
    take_zone(rule, name);
    if (!sync_event_save(&m.store, &e, &zone)) return -EIO;
    want(JOB_CALENDARS, store_number(&m.store, 0, "SELECT account FROM calendars WHERE id=?", "i", e.calendar), 0);
    return saved(call);
}
METHOD(event_delete)
{
    BEGIN;
    int64_t id;
    READ("x", &id);
    int64_t account = store_number(&m.store, 0, "SELECT c.account FROM events e JOIN series s ON s.id=e.series JOIN calendars c ON c.id=s.calendar WHERE e.id=?", "i", id);
    if (!sync_event_delete(&m.store, id)) return -EIO;
    want(JOB_CALENDARS, account, 0);
    return saved(call);
}

static const sd_bus_vtable api[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Check", MAIL_CHECK, "", check, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Older", MAIL_OLDER, "", older, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Text", "x", "", text, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("File", MAIL_ITEM, "", file, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Read", MAIL_ITEM, "", mark, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Move", MAIL_ITEM, "", move, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Answer", MAIL_ANSWER_OF, "", answer, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Draft", MAIL_DRAFT_ALL, "", draft_save, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Attach", MAIL_ATTACH, "", attach, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("DraftDelete", "x", "", draft_delete, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("AccountSave", MAIL_ACCOUNT_ALL, "", account_save, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("AccountRemove", "x", "", account_remove, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("SignIn", MAIL_SIGN_IN_WITH, "", sign, SD_BUS_VTABLE_UNPRIVILEGED | SD_BUS_VTABLE_SENSITIVE),
    SD_BUS_METHOD("SignStop", "", "", sign_stop, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("CalendarShow", "xb", "", calendar_show, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("EventSave", MAIL_EVENT_ALL, "", event_save, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("EventDelete", "x", "", event_delete, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("Changed", "", 0),
    SD_BUS_SIGNAL("News", MAIL_NEWS, 0),
    SD_BUS_SIGNAL("Busy", "b", 0),
    SD_BUS_SIGNAL("Signing", MAIL_SIGNING_NOW, 0),
    SD_BUS_SIGNAL("Progress", MAIL_PROGRESS, 0),
    SD_BUS_SIGNAL("Done", MAIL_DONE, 0),
    SD_BUS_VTABLE_END
};

// Nothing happened for a while. Whoever calls once the name is gone starts the
// next one, and what came before that is still answered.
static int tired(sd_event_source *source, uint64_t at, void *ctx)
{
    (void)source, (void)at, (void)ctx;
    pthread_mutex_lock(&m.lock);
    bool working = m.working || m.count;
    pthread_mutex_unlock(&m.lock);
    if (working) return 0;
    if (!m.leaving) {
        m.leaving = true;
        sd_bus_release_name(m.bus, MAIL_BUS);
        while (sd_bus_process(m.bus, NULL) > 0) {}
        pthread_mutex_lock(&m.lock);
        working = m.working || m.count;
        pthread_mutex_unlock(&m.lock);
    }
    if (!working) return sd_event_exit(m.event, 0);
    m.leaving = false;
    return sd_bus_request_name(m.bus, MAIL_BUS, 0);
}
static int told_to_end(sd_event_source *source, const struct signalfd_siginfo *info, void *ctx)
{
    (void)source, (void)info, (void)ctx;
    return sd_event_exit(m.event, 0);
}

int main(void)
{
    umask(027);
    sigset_t ends;
    sigemptyset(&ends);
    sigaddset(&ends, SIGTERM);
    sigaddset(&ends, SIGINT);
    sigprocmask(SIG_BLOCK, &ends, NULL);
    signal(SIGPIPE, SIG_IGN);
    int stop = eventfd(0, EFD_CLOEXEC);
    m.tell = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (stop < 0 || m.tell < 0 || !store_open(&m.store, MAIL_FOLDER "/mail.db", true)) return 1;
    wire_stop = stop;
    // The last one ended in the middle of sending. Nobody knows if that arrived.
    store_run(&m.store, "UPDATE drafts SET state=? WHERE state=?", "ii", (int64_t)MAIL_FAILED, (int64_t)MAIL_SENDING);
    pthread_t worker;
    if (sd_event_default(&m.event) < 0 || sd_bus_open_system(&m.bus) < 0 || sd_bus_attach_event(m.bus, m.event, 0) < 0 ||
        sd_bus_add_object_vtable(m.bus, NULL, MAIL_BUS_PATH, MAIL_BUS, api, NULL) < 0 ||
        sd_event_add_io(m.event, NULL, m.tell, EPOLLIN, heard, NULL) < 0 || sd_event_add_signal(m.event, NULL, SIGTERM, told_to_end, NULL) < 0 ||
        sd_event_add_signal(m.event, NULL, SIGINT, told_to_end, NULL) < 0 ||
        sd_event_add_time(m.event, &m.idle, CLOCK_MONOTONIC, UINT64_MAX, 1000000, tired, NULL) < 0 ||
        pthread_create(&worker, NULL, work, NULL)) return 1;
    rest();
    if (sd_bus_request_name(m.bus, MAIL_BUS, 0) < 0) return 1;
    int r = sd_event_loop(m.event);
    pthread_mutex_lock(&m.lock);
    m.ending = true;
    pthread_cond_signal(&m.more);
    pthread_mutex_unlock(&m.lock);
    uint64_t one = 1;
    (void)!write(stop, &one, sizeof one);
    pthread_join(worker, NULL);
    hold(false);
    sd_bus_flush_close_unref(m.bus);
    store_close(&m.store);
    return r < 0;
}
