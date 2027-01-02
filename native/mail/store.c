#define _GNU_SOURCE
#include "store.h"
#include "text.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// As in native/phone/records.c: a change is whole and kept, or never happened,
// and the shell can read without write access.
#define WRITER "PRAGMA journal_mode=TRUNCATE; PRAGMA synchronous=NORMAL; PRAGMA secure_delete=ON; PRAGMA foreign_keys=ON;"
#define COMMON "PRAGMA temp_store=MEMORY; PRAGMA cache_size=-512;"

// One step for each version. Add new ones at the end and only ever add to the
// tables, since an update can be rolled back and old software then reads them.
static const char *const versions[] = {
    "CREATE TABLE accounts(id INTEGER PRIMARY KEY AUTOINCREMENT, kind INTEGER NOT NULL, address TEXT NOT NULL UNIQUE,"
    " name TEXT NOT NULL DEFAULT '', user TEXT NOT NULL DEFAULT '', imap TEXT NOT NULL DEFAULT '', smtp TEXT NOT NULL DEFAULT '',"
    " dav TEXT NOT NULL DEFAULT '', home TEXT NOT NULL DEFAULT '', mail INTEGER NOT NULL DEFAULT 1, calendar INTEGER NOT NULL DEFAULT 1,"
    " trouble INTEGER NOT NULL DEFAULT 0, calendar_trouble INTEGER NOT NULL DEFAULT 0);"
    // Where the server keeps what. Highest is its last change, if it counts them.
    "CREATE TABLE folders(account INTEGER NOT NULL REFERENCES accounts ON DELETE CASCADE, role INTEGER NOT NULL,"
    " remote TEXT NOT NULL, validity INTEGER NOT NULL DEFAULT 0, next INTEGER NOT NULL DEFAULT 0,"
    " highest INTEGER NOT NULL DEFAULT 0, more INTEGER NOT NULL DEFAULT 1, PRIMARY KEY(account, role));"
    // Role is where the owner sees a mail. Kept and uid are where the server has
    // it until the ops are done.
    "CREATE TABLE mails(id INTEGER PRIMARY KEY AUTOINCREMENT, account INTEGER NOT NULL REFERENCES accounts ON DELETE CASCADE,"
    " role INTEGER NOT NULL, kept INTEGER NOT NULL, uid INTEGER, remote TEXT, time INTEGER NOT NULL,"
    " unread INTEGER NOT NULL DEFAULT 0, many INTEGER NOT NULL DEFAULT 0, name TEXT NOT NULL DEFAULT '', address TEXT NOT NULL DEFAULT '',"
    " recipients TEXT NOT NULL DEFAULT '', subject TEXT NOT NULL DEFAULT '', message TEXT NOT NULL DEFAULT '', parent TEXT NOT NULL DEFAULT '',"
    " text_is INTEGER NOT NULL DEFAULT 0, UNIQUE(account, kept, uid), UNIQUE(account, remote));"
    "CREATE INDEX mails_shown ON mails(role, time);"
    "CREATE INDEX mails_unread ON mails(account) WHERE unread AND role=0;"
    // The parts that a text is made from. What: 0 plain, 1 a page, 2 an invitation.
    "CREATE TABLE sources(mail INTEGER NOT NULL REFERENCES mails ON DELETE CASCADE, what INTEGER NOT NULL, part TEXT NOT NULL,"
    " charset TEXT NOT NULL, encoding TEXT NOT NULL, size INTEGER NOT NULL, PRIMARY KEY(mail, what)) WITHOUT ROWID;"
    "CREATE TABLE texts(mail INTEGER PRIMARY KEY REFERENCES mails ON DELETE CASCADE, text TEXT NOT NULL);"
    "CREATE TABLE links(mail INTEGER NOT NULL REFERENCES mails ON DELETE CASCADE, n INTEGER NOT NULL, text TEXT NOT NULL, url TEXT NOT NULL,"
    " PRIMARY KEY(mail, n)) WITHOUT ROWID;"
    "CREATE TABLE files(mail INTEGER NOT NULL REFERENCES mails ON DELETE CASCADE, n INTEGER NOT NULL, part TEXT NOT NULL,"
    " name TEXT NOT NULL, type TEXT NOT NULL, encoding TEXT NOT NULL, size INTEGER NOT NULL, state INTEGER NOT NULL DEFAULT 0,"
    " percent INTEGER NOT NULL DEFAULT 0, path TEXT NOT NULL DEFAULT '', used INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(mail, n)) WITHOUT ROWID;"
    "CREATE TABLE invites(mail INTEGER PRIMARY KEY REFERENCES mails ON DELETE CASCADE, uid TEXT NOT NULL, start INTEGER NOT NULL,"
    " end INTEGER NOT NULL, all_day INTEGER NOT NULL, repeats INTEGER NOT NULL, cancelled INTEGER NOT NULL, reply INTEGER NOT NULL DEFAULT 0,"
    " title TEXT NOT NULL, place TEXT NOT NULL, organiser TEXT NOT NULL, source TEXT NOT NULL, answer TEXT NOT NULL DEFAULT '');"
    "CREATE TABLE drafts(id INTEGER PRIMARY KEY, account INTEGER NOT NULL, about INTEGER NOT NULL, how INTEGER NOT NULL,"
    " state INTEGER NOT NULL, recipients TEXT NOT NULL, subject TEXT NOT NULL, text TEXT NOT NULL, file TEXT NOT NULL, time INTEGER NOT NULL,"
    " calendar TEXT NOT NULL DEFAULT '', message TEXT NOT NULL DEFAULT '');"
    // What was done here and not yet there, in order. Kind: 0 read, 1 unread, 2 moved, 3 deleted,
    // 4 an event saved, 5 an event deleted, 6 an answer.
    "CREATE TABLE ops(id INTEGER PRIMARY KEY AUTOINCREMENT, account INTEGER NOT NULL REFERENCES accounts ON DELETE CASCADE,"
    " kind INTEGER NOT NULL, item INTEGER NOT NULL, target INTEGER NOT NULL DEFAULT 0, tries INTEGER NOT NULL DEFAULT 0);"
    "CREATE INDEX ops_item ON ops(item);"
    "CREATE TABLE people(address TEXT PRIMARY KEY COLLATE NOCASE, name TEXT NOT NULL, times INTEGER NOT NULL, last INTEGER NOT NULL) WITHOUT ROWID;"
    "CREATE TABLE calendars(id INTEGER PRIMARY KEY AUTOINCREMENT, account INTEGER NOT NULL REFERENCES accounts ON DELETE CASCADE,"
    " remote TEXT NOT NULL, name TEXT NOT NULL, writable INTEGER NOT NULL DEFAULT 1, shown INTEGER NOT NULL DEFAULT 1,"
    " state TEXT NOT NULL DEFAULT '', filled INTEGER NOT NULL DEFAULT 0, UNIQUE(account, remote));"
    // One file of a calendar: an event with all its times. Source is there as long as
    // the server doesn't have a new one yet.
    "CREATE TABLE series(id INTEGER PRIMARY KEY AUTOINCREMENT, calendar INTEGER NOT NULL REFERENCES calendars ON DELETE CASCADE,"
    " remote TEXT NOT NULL, etag TEXT NOT NULL DEFAULT '', uid TEXT NOT NULL DEFAULT '', reply INTEGER NOT NULL DEFAULT 0, source TEXT NOT NULL DEFAULT '',"
    " UNIQUE(calendar, remote));"
    "CREATE INDEX series_uid ON series(uid);"
    "CREATE TABLE events(id INTEGER PRIMARY KEY AUTOINCREMENT, series INTEGER NOT NULL REFERENCES series ON DELETE CASCADE,"
    " which INTEGER NOT NULL, start INTEGER NOT NULL, end INTEGER NOT NULL, all_day INTEGER NOT NULL, repeats INTEGER NOT NULL,"
    " remind INTEGER NOT NULL, title TEXT NOT NULL, place TEXT NOT NULL, seen INTEGER NOT NULL DEFAULT 1, UNIQUE(series, which));"
    "CREATE INDEX events_start ON events(start);"
};
enum { VERSION = sizeof versions / sizeof versions[0] };

static void check(struct store *s, int rc)
{
    rc &= 0xff;
    if (rc == SQLITE_CORRUPT || rc == SQLITE_NOTADB) s->damaged = true;
    if (rc == SQLITE_BUSY) s->busy = true;
}

sqlite3_stmt *store_ask(struct store *s, const char *sql, const char *types, ...)
{
    if (!s->db || s->damaged) return NULL;
    sqlite3_stmt *query = NULL;
    int rc = sqlite3_prepare_v2(s->db, sql, -1, &query, NULL);
    if (rc != SQLITE_OK) {
        check(s, rc);
#ifdef MAIL_TEST
        fprintf(stderr, "%s: %s\n", sqlite3_errmsg(s->db), sql);
#endif
        return NULL;
    }
    va_list values;
    va_start(values, types);
    for (int i = 0; types[i]; ++i) {
        if (types[i] == 'i') {
            sqlite3_bind_int64(query, i + 1, va_arg(values, int64_t));
            continue;
        }
        const char *text = va_arg(values, const char *);
        if (types[i] == 'z' && !*text) sqlite3_bind_null(query, i + 1);
        else sqlite3_bind_text(query, i + 1, text, -1, SQLITE_TRANSIENT);
    }
    va_end(values);
    return query;
}
bool store_row(sqlite3_stmt *query) { return query && sqlite3_step(query) == SQLITE_ROW; }
bool store_done(struct store *s, sqlite3_stmt *query)
{
    if (!query) return false;
    int rc = sqlite3_finalize(query);
    check(s, rc);
#ifdef MAIL_TEST
    if (rc != SQLITE_OK) fprintf(stderr, "%s\n", sqlite3_errmsg(s->db));
#endif
    return rc == SQLITE_OK;
}
bool store_finish(struct store *s, sqlite3_stmt *query)
{
    while (store_row(query)) {}
    return store_done(s, query);
}
int64_t store_value(struct store *s, int64_t otherwise, sqlite3_stmt *query)
{
    int64_t value = store_row(query) ? sqlite3_column_int64(query, 0) : otherwise;
    store_done(s, query);
    return value;
}
void store_text(char *out, size_t size, sqlite3_stmt *query, int column)
{
    const char *text = (const char *)sqlite3_column_text(query, column);
    text_copy(out, size, text ? text : "");
}
bool store_begin(struct store *s) { return store_run(s, "BEGIN IMMEDIATE", ""); }
bool store_commit(struct store *s, bool good)
{
    if (good && store_run(s, "COMMIT", "")) return true;
    if (s->db && !sqlite3_get_autocommit(s->db)) store_run(s, "ROLLBACK", "");
    return false;
}

void store_batch(struct store *s) { if (s->db && sqlite3_get_autocommit(s->db)) store_begin(s); }
void store_pause(struct store *s) { if (s->db && !sqlite3_get_autocommit(s->db)) store_commit(s, true); }

void store_close(struct store *s)
{
    if (s->db) sqlite3_close(s->db);
    s->db = NULL;
}

static bool connect(struct store *s)
{
    int flags = s->writer ? SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE : SQLITE_OPEN_READONLY;
    int rc = sqlite3_open_v2(s->file, &s->db, flags | SQLITE_OPEN_NOMUTEX, NULL);
    if (rc == SQLITE_OK) {
        // The screen can't wait long. link.c looks again for what it couldn't read.
        sqlite3_busy_timeout(s->db, s->writer ? 5000 : 250);
        rc = sqlite3_exec(s->db, s->writer ? COMMON WRITER : COMMON, NULL, NULL, NULL);
        check(s, rc);
    }
    return rc == SQLITE_OK;
}

static bool prepare(struct store *s)
{
    int version = (int)store_number(s, -1, "PRAGMA user_version", "");
    if (!s->writer) return version >= 1;
    for (; version >= 0 && version < VERSION; ++version) {
        char done[32];
        snprintf(done, sizeof done, "PRAGMA user_version=%d", version + 1);
        if (!store_commit(s, store_begin(s) && !sqlite3_exec(s->db, versions[version], NULL, NULL, NULL) &&
                             !sqlite3_exec(s->db, done, NULL, NULL, NULL))) return false;
    }
    return version >= 0;
}

bool store_open(struct store *s, const char *file, bool writer)
{
    *s = (struct store){ .writer = writer };
    COPY(s->file, file);
    if (connect(s) && prepare(s)) return true;
    bool start = writer && s->damaged;
    store_close(s);
    if (!start) return false;
    // The server still has the mails. Only drafts are lost with a broken file.
    char old[300];
    snprintf(old, sizeof old, "%s-journal", file);
    remove(old);
    snprintf(old, sizeof old, "%s.damaged", file);
    rename(file, old);
    s->damaged = false;
    return connect(s) && prepare(s);
}

// --- reading ---

// The shell works out what a moment is called here. Whole days are the same everywhere.
static int64_t midnight(int day)
{
    time_t when = (time_t)(day - FIRST_DAY_OF_1970) * DAY_S;
    struct tm t;
    gmtime_r(&when, &t);
    t.tm_isdst = -1;
    return (int64_t)mktime(&t);
}
static int day_of(int64_t when)
{
    time_t at = (time_t)when;
    struct tm t;
    localtime_r(&at, &t);
    return (int)(timegm(&t) / DAY_S) + FIRST_DAY_OF_1970;
}

int store_accounts(struct store *s, struct mail_account out[MAIL_ACCOUNTS])
{
    sqlite3_stmt *q = store_ask(s, "SELECT id, kind, trouble, mail, calendar, address, name, calendar_trouble FROM accounts ORDER BY id LIMIT ?", "i", (int64_t)MAIL_ACCOUNTS);
    int n = 0;
    while (store_row(q)) {
        struct mail_account *a = &out[n++];
        *a = (struct mail_account){ .id = sqlite3_column_int64(q, 0), .kind = (enum mail_kind)sqlite3_column_int(q, 1),
            .trouble = (enum mail_trouble)sqlite3_column_int(q, 2), .calendar_trouble = (enum mail_trouble)sqlite3_column_int(q, 7), .mail = sqlite3_column_int(q, 3), .calendar = sqlite3_column_int(q, 4) };
        STORE_TEXT(a->address, q, 5);
        STORE_TEXT(a->name, q, 6);
    }
    store_done(s, q);
    return n;
}

// An account whose mail is switched off keeps it and doesn't show it.
#define OF_ACCOUNT "(?1=0 OR account=?1) AND account IN (SELECT id FROM accounts WHERE mail)"
int store_count(struct store *s, int64_t account, enum mail_folder folder)
{
    if (folder == MAIL_DRAFTS) return (int)store_number(s, 0, "SELECT count(*) FROM drafts WHERE (?1=0 OR account=?1)", "i", account);
    return (int)store_number(s, 0, "SELECT count(*) FROM mails WHERE role=?2 AND " OF_ACCOUNT, "ii", account, (int64_t)folder);
}

static void head(struct mail_head *h, sqlite3_stmt *q)
{
    *h = (struct mail_head){ .id = sqlite3_column_int64(q, 0), .when = sqlite3_column_int64(q, 1),
        .state = (enum mail_state)sqlite3_column_int(q, 2), .unread = sqlite3_column_int(q, 3) };
    STORE_TEXT(h->name, q, 4);
    STORE_TEXT(h->subject, q, 5);
}
int store_heads(struct store *s, int64_t account, enum mail_folder folder, int first, struct mail_head *out, int max)
{
    sqlite3_stmt *q = folder == MAIL_DRAFTS ?
        store_ask(s, "SELECT id, time, state, 0, recipients, subject FROM drafts WHERE (?1=0 OR account=?1) ORDER BY time DESC, id DESC LIMIT ?3 OFFSET ?4",
                  "iiii", account, (int64_t)folder, (int64_t)max, (int64_t)first) :
        store_ask(s, "SELECT id, time, 0, unread, CASE WHEN name='' THEN address ELSE name END, subject FROM mails"
                     " WHERE role=?2 AND " OF_ACCOUNT " ORDER BY time DESC, id DESC LIMIT ?3 OFFSET ?4",
                  "iiii", account, (int64_t)folder, (int64_t)max, (int64_t)first);
    int n = 0;
    while (n < max && store_row(q)) head(&out[n++], q);
    store_done(s, q);
    return n;
}
int store_unread(struct store *s, int64_t account)
{
    return (int)store_number(s, 0, "SELECT count(*) FROM mails WHERE unread AND role=0 AND " OF_ACCOUNT, "i", account);
}
bool store_older(struct store *s, int64_t account, enum mail_folder folder)
{
    return folder != MAIL_DRAFTS && store_number(s, 0, "SELECT 1 FROM folders WHERE role=?2 AND more AND validity AND " OF_ACCOUNT, "ii", account, (int64_t)folder);
}

bool store_mail(struct store *s, int64_t id, struct mail *out)
{
    *out = (struct mail){0};
    sqlite3_stmt *q = store_ask(s, "SELECT account, time, role, many, text_is, (SELECT count(*) FROM files WHERE mail=mails.id),"
        " (SELECT count(*) FROM links WHERE mail=mails.id), name, address, subject, recipients FROM mails WHERE id=?", "i", id);
    bool there = store_row(q);
    if (there) {
        *out = (struct mail){ .id = id, .account = sqlite3_column_int64(q, 0), .when = sqlite3_column_int64(q, 1),
            .folder = (enum mail_folder)sqlite3_column_int(q, 2), .many = sqlite3_column_int(q, 3), .text_is = (enum mail_part)sqlite3_column_int(q, 4),
            .files = sqlite3_column_int(q, 5), .links = sqlite3_column_int(q, 6) };
        STORE_TEXT(out->name, q, 7);
        STORE_TEXT(out->address, q, 8);
        STORE_TEXT(out->subject, q, 9);
        STORE_TEXT(out->to, q, 10);
    }
    store_done(s, q);
    if (!there) return false;
    // The calendar knows best, since it can be answered anywhere.
    q = store_ask(s, "SELECT start, end, all_day, repeats, cancelled, coalesce((SELECT target FROM ops WHERE kind=6 AND item=mail),"
        " (SELECT nullif(s.reply, 0) FROM series s JOIN calendars c ON c.id=s.calendar WHERE s.uid=invites.uid AND c.account=?2), reply), title, place FROM invites WHERE mail=?1",
        "ii", id, out->account);
    if (store_row(q)) {
        struct mail_invite *i = &out->invite;
        bool days = sqlite3_column_int(q, 2);
        int64_t start = sqlite3_column_int64(q, 0), end = sqlite3_column_int64(q, 1);
        if (days) start = midnight((int)(start / DAY_S) + FIRST_DAY_OF_1970), end = midnight((int)(end / DAY_S) + FIRST_DAY_OF_1970);
        *i = (struct mail_invite){ .any = true, .start = start * 1000, .end = end * 1000, .all_day = days,
            .repeats = sqlite3_column_int(q, 3), .cancelled = sqlite3_column_int(q, 4), .reply = (enum mail_reply)sqlite3_column_int(q, 5) };
        STORE_TEXT(i->title, q, 6);
        STORE_TEXT(i->place, q, 7);
    }
    store_done(s, q);
    return true;
}
int store_mail_text(struct store *s, int64_t id, char *out, int size)
{
    sqlite3_stmt *q = store_ask(s, "SELECT text FROM texts WHERE mail=?", "i", id);
    *out = 0;
    if (store_row(q)) store_text(out, (size_t)size, q, 0);
    store_done(s, q);
    return (int)strlen(out);
}
bool store_link(struct store *s, int64_t id, int i, struct mail_link *out)
{
    sqlite3_stmt *q = store_ask(s, "SELECT text, url FROM links WHERE mail=? AND n=?", "ii", id, (int64_t)i);
    bool there = store_row(q);
    if (there) {
        STORE_TEXT(out->text, q, 0);
        STORE_TEXT(out->url, q, 1);
    }
    store_done(s, q);
    return there;
}
bool store_file(struct store *s, int64_t id, int i, struct mail_file *out)
{
    sqlite3_stmt *q = store_ask(s, "SELECT name, type, size, state, percent, path FROM files WHERE mail=? AND n=?", "ii", id, (int64_t)i);
    bool there = store_row(q);
    if (there) {
        *out = (struct mail_file){ .size = sqlite3_column_int64(q, 2), .is = (enum mail_part)sqlite3_column_int(q, 3), .percent = sqlite3_column_int(q, 4) };
        STORE_TEXT(out->name, q, 0);
        STORE_TEXT(out->type, q, 1);
        STORE_TEXT(out->path, q, 5);
    }
    store_done(s, q);
    return there;
}
bool store_draft(struct store *s, int64_t id, struct mail_draft *out)
{
    sqlite3_stmt *q = store_ask(s, "SELECT account, about, how, state, recipients, subject, text, file FROM drafts WHERE id=?", "i", id);
    bool there = store_row(q);
    if (there) {
        *out = (struct mail_draft){ .id = id, .account = sqlite3_column_int64(q, 0), .about = sqlite3_column_int64(q, 1),
            .how = (enum mail_how)sqlite3_column_int(q, 2), .state = (enum mail_state)sqlite3_column_int(q, 3) };
        STORE_TEXT(out->to, q, 4);
        STORE_TEXT(out->subject, q, 5);
        STORE_TEXT(out->text, q, 6);
        STORE_TEXT(out->file, q, 7);
    }
    store_done(s, q);
    return there;
}
int store_people(struct store *s, const char *start, struct mail_person *out, int max)
{
    // Any word of a name may be the one that is typed.
    char begin[MAIL_ADDRESS + 2], within[MAIL_ADDRESS + 4];
    int n = 0;
    for (const char *c = start; *c && n < MAIL_ADDRESS - 2; ++c) if (!strchr("%_", *c)) begin[n++] = *c;
    begin[n] = '%';
    begin[n+1] = 0;
    snprintf(within, sizeof within, "%% %s", begin);
    sqlite3_stmt *q = store_ask(s, "SELECT name, address FROM people WHERE address LIKE ?1 OR name LIKE ?1 OR name LIKE ?2"
                                   " ORDER BY times DESC, last DESC LIMIT ?3", "ssi", begin, within, (int64_t)max);
    n = 0;
    while (n < max && store_row(q)) {
        STORE_TEXT(out[n].name, q, 0);
        STORE_TEXT(out[n++].address, q, 1);
    }
    store_done(s, q);
    return n;
}

int store_calendars(struct store *s, struct calendar *out, int max)
{
    sqlite3_stmt *q = store_ask(s, "SELECT c.id, c.account, c.writable, c.shown, c.name FROM calendars c JOIN accounts a ON a.id=c.account"
                                   " WHERE a.calendar ORDER BY c.account, c.id LIMIT ?", "i", (int64_t)max);
    int n = 0;
    while (n < max && store_row(q)) {
        struct calendar *c = &out[n++];
        *c = (struct calendar){ .id = sqlite3_column_int64(q, 0), .account = sqlite3_column_int64(q, 1), .writable = sqlite3_column_int(q, 2), .shown = sqlite3_column_int(q, 3) };
        STORE_TEXT(c->name, q, 4);
    }
    store_done(s, q);
    return n;
}

#define EVENT "SELECT e.id, s.calendar, e.start, e.end, e.all_day, e.repeats, c.writable, e.remind, e.title, e.place" \
              " FROM events e JOIN series s ON s.id=e.series JOIN calendars c ON c.id=s.calendar JOIN accounts a ON a.id=c.account WHERE a.calendar AND c.shown"
static void event(struct agenda *e, sqlite3_stmt *q)
{
    int64_t start = sqlite3_column_int64(q, 2), end = sqlite3_column_int64(q, 3);
    *e = (struct agenda){ .id = sqlite3_column_int64(q, 0), .calendar = sqlite3_column_int64(q, 1), .all_day = sqlite3_column_int(q, 4),
        .repeats = sqlite3_column_int(q, 5), .writable = sqlite3_column_int(q, 6), .remind = sqlite3_column_int(q, 7) };
    if (e->all_day) {
        e->day = (int)(start / DAY_S) + FIRST_DAY_OF_1970;
        e->last = (int)(end / DAY_S) + FIRST_DAY_OF_1970 - 1;
        start = midnight(e->day);
        end = midnight(e->last + 1);
    } else {
        e->day = day_of(start);
        e->last = day_of(end > start ? end - 1 : end);
    }
    e->start = start * 1000;
    e->end = end * 1000;
    STORE_TEXT(e->title, q, 8);
    STORE_TEXT(e->place, q, 9);
}
int store_agenda(struct store *s, int day, int last, struct agenda *out, int max)
{
    // No event is longer than a year. Without that line each look would read all the old ones.
    int64_t from = midnight(day) - DAY_S, to = midnight(last + 1) + DAY_S;
    sqlite3_stmt *q = store_ask(s, EVENT " AND e.start BETWEEN ?1-367*86400 AND ?2 AND e.end>=?1 ORDER BY e.all_day DESC, e.start, e.id", "ii", from, to);
    int n = 0;
    while (n < max && store_row(q)) {
        event(&out[n], q);
        if (out[n].day <= last && out[n].last >= day) ++n;
    }
    store_done(s, q);
    return n;
}
bool store_event(struct store *s, int64_t id, struct agenda *out)
{
    sqlite3_stmt *q = store_ask(s, EVENT " AND e.id=?", "i", id);
    bool there = store_row(q);
    if (there) event(out, q);
    store_done(s, q);
    return there;
}
uint32_t store_agenda_days(struct store *s, int first)
{
    int64_t from = midnight(first) - DAY_S, to = midnight(first + 31) + DAY_S;
    sqlite3_stmt *q = store_ask(s, EVENT " AND e.start BETWEEN ?1-367*86400 AND ?2 AND e.end>=?1", "ii", from, to);
    uint32_t days = 0;
    while (store_row(q)) {
        struct agenda e;
        event(&e, q);
        for (int day = e.day > first ? e.day : first; day <= e.last && day < first + 31; ++day) days |= 1u << (day - first);
    }
    store_done(s, q);
    return days;
}

// By the time of the reminder. A whole day begins at another moment here than in
// the table, so they begin a little sooner than asked and can be a little out of order.
enum { AROUND = 15 * 3600 };
#define REMINDERS EVENT " AND e.remind!=-1 AND e.start-e.remind*60>? ORDER BY e.start-e.remind*60, e.id"
static int64_t reminder_at(const struct agenda *e) { return e->start - e->remind * 60000LL; }

int store_reminders(struct store *s, int64_t after, int64_t until, struct agenda *out, int max)
{
    sqlite3_stmt *q = store_ask(s, REMINDERS, "i", after / 1000 - AROUND);
    int n = 0;
    while (n < max && store_row(q)) {
        event(&out[n], q);
        int64_t at = reminder_at(&out[n]);
        if (at > until + 2 * AROUND * 1000LL) break;
        if (at > after && at <= until) ++n;
    }
    store_done(s, q);
    return n;
}
int64_t store_next_reminder(struct store *s, int64_t after)
{
    sqlite3_stmt *q = store_ask(s, REMINDERS, "i", after / 1000 - AROUND);
    int64_t next = 0;
    while (store_row(q)) {
        struct agenda e;
        event(&e, q);
        int64_t at = reminder_at(&e);
        if (next && at > next + 2 * AROUND * 1000LL) break;
        if (at > after && (!next || at < next)) next = at;
    }
    store_done(s, q);
    return next;
}
