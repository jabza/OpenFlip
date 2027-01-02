#define _POSIX_C_SOURCE 200809L
#include "records.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Somebody can pull the battery at any moment. A rollback journal that's synced
// before the file changes, and again when it's emptied, means that a change is
// either whole and kept or never happened. It also lets the shell read without
// write access, where a write-ahead log needs a shared-memory file for that.
#define WRITER "PRAGMA journal_mode=TRUNCATE; PRAGMA synchronous=FULL; PRAGMA secure_delete=ON;"
#define COMMON "PRAGMA temp_store=MEMORY; PRAGMA cache_size=-256;"

// One step for each version. Add new ones at the end and only ever add to the
// tables, since an update can be rolled back and old software then reads them.
static const char *const versions[] = {
    "CREATE TABLE settings(key TEXT PRIMARY KEY, value TEXT NOT NULL);"
    "CREATE TABLE contacts(id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL, number TEXT NOT NULL);"
    "CREATE TABLE threads(id INTEGER PRIMARY KEY, number TEXT NOT NULL UNIQUE,"
    " draft TEXT NOT NULL DEFAULT '', drafted INTEGER NOT NULL DEFAULT 0);"
    "CREATE TABLE texts(id INTEGER PRIMARY KEY AUTOINCREMENT, thread INTEGER NOT NULL,"
    " time INTEGER NOT NULL, state INTEGER NOT NULL, seen INTEGER NOT NULL,"
    " reference INTEGER NOT NULL DEFAULT -1, text TEXT NOT NULL);"
    "CREATE INDEX texts_thread ON texts(thread, id);"
    "CREATE INDEX texts_unread ON texts(thread) WHERE seen=0;"
    // Path is empty once the call is over. Since is its monotonic answer time.
    "CREATE TABLE calls(id INTEGER PRIMARY KEY AUTOINCREMENT, number TEXT NOT NULL,"
    " time INTEGER NOT NULL, kind INTEGER NOT NULL, seconds INTEGER NOT NULL DEFAULT 0,"
    " seen INTEGER NOT NULL DEFAULT 1, since INTEGER NOT NULL DEFAULT 0, path TEXT NOT NULL);"
};
enum { VERSION = sizeof versions / sizeof versions[0] };

static void check(struct records *r, int rc)
{
    rc &= 0xff;
    if (rc == SQLITE_CORRUPT || rc == SQLITE_NOTADB) r->damaged = true;
}

// Types has one letter for each value: i for int64_t and s for a string.
static sqlite3_stmt *ask(struct records *r, const char *sql, const char *types, ...)
{
    if (!r->db || r->damaged) return NULL;
    sqlite3_stmt *query = NULL;
    int rc = sqlite3_prepare_v2(r->db, sql, -1, &query, NULL);
    if (rc != SQLITE_OK) {
        check(r, rc);
        return NULL;
    }
    va_list values;
    va_start(values, types);
    for (int i = 0; types[i]; ++i) {
        if (types[i] == 'i') sqlite3_bind_int64(query, i + 1, va_arg(values, int64_t));
        else sqlite3_bind_text(query, i + 1, va_arg(values, const char *), -1, SQLITE_TRANSIENT);
    }
    va_end(values);
    return query;
}

static bool row(sqlite3_stmt *query) { return query && sqlite3_step(query) == SQLITE_ROW; }

static bool finish(struct records *r, sqlite3_stmt *query)
{
    if (!query) return false;
    int rc = sqlite3_finalize(query);
    check(r, rc);
    return rc == SQLITE_OK;
}

static bool run(struct records *r, sqlite3_stmt *query)
{
    while (row(query)) {}
    return finish(r, query);
}
#define RUN(r, sql, ...) run(r, ask(r, sql, __VA_ARGS__))

static int64_t number_from(struct records *r, sqlite3_stmt *query, int64_t otherwise)
{
    int64_t value = row(query) ? sqlite3_column_int64(query, 0) : otherwise;
    finish(r, query);
    return value;
}

static bool begin(struct records *r) { return RUN(r, "BEGIN IMMEDIATE", ""); }
static bool commit(struct records *r, bool ok)
{
    if (ok && RUN(r, "COMMIT", "")) return true;
    if (r->db && !sqlite3_get_autocommit(r->db)) RUN(r, "ROLLBACK", "");
    return false;
}

void records_copy(char *out, int size, const char *text)
{
    int n = text ? (int)strlen(text) : 0;
    if (n >= size)
        for (n = size - 1; n && (text[n] & 0xc0) == 0x80;) --n;
    if (n) memcpy(out, text, n);
    out[n] = 0;
}

static void copy(char *out, int size, sqlite3_stmt *query, int column)
{
    records_copy(out, size, (const char *)sqlite3_column_text(query, column));
}

static bool connect(struct records *r)
{
    int flags = r->writer ? SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE : SQLITE_OPEN_READONLY;
    int rc = sqlite3_open_v2(r->file, &r->db, flags | SQLITE_OPEN_NOMUTEX, NULL);
    if (rc == SQLITE_OK) {
        sqlite3_busy_timeout(r->db, r->writer ? 2000 : 250);
        rc = sqlite3_exec(r->db, r->writer ? COMMON WRITER : COMMON, NULL, NULL, NULL);
        check(r, rc);
    }
    return rc == SQLITE_OK;
}

static void inspect(struct records *r)
{
    sqlite3_stmt *query = ask(r, "PRAGMA quick_check(1)", "");
    if (row(query) && strcmp((const char *)sqlite3_column_text(query, 0), "ok")) r->damaged = true;
    finish(r, query);
}

static bool prepare(struct records *r)
{
    int version = number_from(r, ask(r, "PRAGMA user_version", ""), -1);
    if (!r->writer) return version >= 1;
    for (; version >= 0 && version < VERSION; ++version) {
        char done[32];
        snprintf(done, sizeof done, "PRAGMA user_version=%d", version + 1);
        if (!commit(r, begin(r) && !sqlite3_exec(r->db, versions[version], NULL, NULL, NULL) &&
                       !sqlite3_exec(r->db, done, NULL, NULL, NULL))) return false;
    }
    return version >= 0;
}

// Keeps the damaged file for a later rescue and starts an empty one. The
// journal goes first. Left behind, it would be applied to the new file.
bool records_mend(struct records *r)
{
    if (!r->damaged || !r->writer) return false;
    records_close(r);
    r->damaged = false;
    char from[256], to[256];
    int n = 1;
    do snprintf(to, sizeof to, "%s.damaged%d", r->file, n);
    while (!access(to, F_OK) && ++n < 10);
    snprintf(from, sizeof from, "%s-journal", r->file);
    snprintf(to, sizeof to, "%s.damaged%d-journal", r->file, n);
    rename(from, to);
    snprintf(to, sizeof to, "%s.damaged%d", r->file, n);
    if (rename(r->file, to) || !connect(r) || !prepare(r)) records_close(r);
    return true;
}

bool records_open(struct records *r, const char *file, bool writer)
{
    *r = (struct records){.file = file, .writer = writer};
    bool ok = connect(r);
    if (ok && writer) inspect(r);
    if (!records_mend(r) && !(ok && prepare(r))) records_close(r);
    return r->db;
}

void records_close(struct records *r)
{
    sqlite3_close_v2(r->db);
    r->db = NULL;
}

// Settings and people

bool records_set(struct records *r, const char *key, const char *value)
{
    return RUN(r, "INSERT OR REPLACE INTO settings VALUES(?,?)", "ss", key, value);
}

bool records_get(struct records *r, const char *key, char *out, int size)
{
    sqlite3_stmt *query = ask(r, "SELECT value FROM settings WHERE key=?", "s", key);
    *out = 0;
    if (row(query)) copy(out, size, query, 0);
    return finish(r, query);
}

bool records_contact_save(struct records *r, const struct contact *c)
{
    if (!c->id) return RUN(r, "INSERT INTO contacts(name,number) VALUES(?,?)", "ss", c->name, c->number);
    return RUN(r, "UPDATE contacts SET name=?, number=? WHERE id=?", "ssi", c->name, c->number, c->id);
}

bool records_contact_delete(struct records *r, int64_t id)
{
    return RUN(r, "DELETE FROM contacts WHERE id=?", "i", id);
}

// Grows a list while a query is read. Returns the new entry, or NULL.
static void *grow(void **list, int count, size_t size)
{
    if (count & (count - 1)) return (char *)*list + count * size; // Room up to a power of two.
    void *larger = realloc(*list, (count ? 2 * count : 1) * size);
    if (!larger) return NULL;
    *list = larger;
    return memset((char *)larger + count * size, 0, (count ? count : 1) * size);
}

static int listed(struct records *r, sqlite3_stmt *query, void **list, int count, void **out)
{
    if (!finish(r, query)) {
        free(*list);
        return -1;
    }
    *out = *list;
    return count;
}

int records_contacts(struct records *r, struct contact **out)
{
    void *list = NULL;
    int count = 0;
    sqlite3_stmt *query = ask(r, "SELECT id, name, number FROM contacts", "");
    for (struct contact *c; row(query) && (c = grow(&list, count, sizeof *c)); ++count) {
        c->id = sqlite3_column_int64(query, 0);
        copy(c->name, sizeof c->name, query, 1);
        copy(c->number, sizeof c->number, query, 2);
    }
    return listed(r, query, &list, count, (void **)out);
}

// Texts

static int64_t thread(struct records *r, const char *number)
{
    int64_t id = 0;
    sqlite3_stmt *query = ask(r, "SELECT id, number FROM threads", "");
    while (!id && row(query)) {
        const char *known = (const char *)sqlite3_column_text(query, 1);
        if (known && (!strcmp(known, number) || phone_same_number(known, number)))
            id = sqlite3_column_int64(query, 0);
    }
    finish(r, query);
    return id;
}

static int64_t thread_for(struct records *r, const char *number)
{
    int64_t id = thread(r, number);
    if (id || !RUN(r, "INSERT INTO threads(number) VALUES(?)", "s", number)) return id;
    return sqlite3_last_insert_rowid(r->db);
}

static bool tidy(struct records *r)
{
    return RUN(r, "DELETE FROM threads WHERE draft='' AND id NOT IN (SELECT thread FROM texts)", "");
}

static int64_t add_text(struct records *r, int64_t to, const char *text, int64_t when, enum sms_state state)
{
    bool ok = to && RUN(r, "INSERT INTO texts(thread,time,state,seen,text) VALUES(?,?,?,?,?)", "iiiis",
                        to, when, (int64_t)state, (int64_t)(state != SMS_RECEIVED), text);
    return ok ? sqlite3_last_insert_rowid(r->db) : 0;
}

enum records_received records_text_received(struct records *r, const char *number, const char *text,
                                            int64_t when)
{
    int64_t from = begin(r) ? thread_for(r, number) : 0;
    bool known = from && number_from(r, ask(r, "SELECT 1 FROM texts WHERE thread=? AND time=? AND state=? AND text=?",
                                            "iiis", from, when, (int64_t)SMS_RECEIVED, text), 0);
    bool ok = commit(r, known || add_text(r, from, text, when, SMS_RECEIVED));
    return !ok ? RECEIVED_LOST : known ? RECEIVED_BEFORE : RECEIVED_NOW;
}

int64_t records_text_send(struct records *r, const char *number, const char *text, int64_t when)
{
    int64_t to = begin(r) ? thread_for(r, number) : 0;
    // The draft becomes the text, both or neither.
    int64_t id = RUN(r, "UPDATE threads SET draft='' WHERE id=?", "i", to) ?
                 add_text(r, to, text, when, SMS_SENDING) : 0;
    return commit(r, id) ? id : 0;
}

bool records_text_retry(struct records *r, int64_t id)
{
    return RUN(r, "UPDATE texts SET state=? WHERE id=? AND state=?", "iii", (int64_t)SMS_SENDING, id,
               (int64_t)SMS_FAILED) && sqlite3_changes(r->db) == 1;
}

bool records_texts_unsent(struct records *r)
{
    return RUN(r, "UPDATE texts SET state=? WHERE state=?", "ii", (int64_t)SMS_FAILED, (int64_t)SMS_SENDING);
}

bool records_text_result(struct records *r, int64_t id, enum sms_state state, unsigned reference)
{
    return RUN(r, "UPDATE texts SET state=?, reference=? WHERE id=?", "iii",
               (int64_t)state, (int64_t)reference, id);
}

int64_t records_text_report(struct records *r, const char *number, unsigned reference,
                            enum sms_state state)
{
    // References count to 255 and start over, so take the newest.
    int64_t id = number_from(r, ask(r, "SELECT id FROM texts WHERE thread=? AND reference=? AND state=?"
                                    " ORDER BY id DESC LIMIT 1", "iii", thread(r, number),
                                    (int64_t)reference, (int64_t)SMS_SENT), 0);
    return id && RUN(r, "UPDATE texts SET state=? WHERE id=?", "ii", (int64_t)state, id) ? id : 0;
}

char *records_text_outgoing(struct records *r, int64_t id, char number[PHONE_NUMBER])
{
    char *text = NULL;
    sqlite3_stmt *query = ask(r, "SELECT number, text FROM texts JOIN threads ON threads.id=thread"
                              " WHERE texts.id=? AND state<>?", "ii", id, (int64_t)SMS_RECEIVED);
    if (row(query)) {
        copy(number, PHONE_NUMBER, query, 0);
        const char *found = (const char *)sqlite3_column_text(query, 1);
        text = found ? strdup(found) : NULL;
    }
    finish(r, query);
    return text;
}

bool records_text_delete(struct records *r, int64_t id)
{
    return commit(r, begin(r) && RUN(r, "DELETE FROM texts WHERE id=?", "i", id) && tidy(r));
}

bool records_draft_save(struct records *r, const char *number, const char *text, int64_t when)
{
    int64_t to = begin(r) ? *text ? thread_for(r, number) : thread(r, number) : 0;
    return commit(r, RUN(r, "UPDATE threads SET draft=?, drafted=? WHERE id=?", "sii", text, when, to) && tidy(r));
}

bool records_conversation_read(struct records *r, const char *number)
{
    return RUN(r, "UPDATE texts SET seen=1 WHERE thread=? AND seen=0", "i", thread(r, number));
}

bool records_conversation_delete(struct records *r, const char *number)
{
    int64_t id = thread(r, number);
    return commit(r, begin(r) && RUN(r, "DELETE FROM texts WHERE thread=?", "i", id) &&
                     RUN(r, "DELETE FROM threads WHERE id=?", "i", id));
}

int records_conversations(struct records *r, struct conversation **out)
{
    void *list = NULL;
    int count = 0;
    sqlite3_stmt *query = ask(r,
        "SELECT number, draft<>'', CASE WHEN draft<>'' THEN draft ELSE text END,"
        " CASE WHEN draft<>'' THEN drafted ELSE time END AS newest, state,"
        " (SELECT count(*) FROM texts WHERE thread=threads.id AND seen=0)"
        " FROM threads LEFT JOIN texts ON texts.id=(SELECT max(id) FROM texts WHERE thread=threads.id)"
        " WHERE draft<>'' OR text IS NOT NULL ORDER BY newest DESC, texts.id DESC", "");
    for (struct conversation *c; row(query) && (c = grow(&list, count, sizeof *c)); ++count) {
        copy(c->number, sizeof c->number, query, 0);
        c->draft = sqlite3_column_int(query, 1);
        copy(c->text, sizeof c->text, query, 2);
        c->when = sqlite3_column_int64(query, 3);
        int state = sqlite3_column_int(query, 4);
        c->mine = c->draft || state != SMS_RECEIVED;
        c->failed = !c->draft && state == SMS_FAILED;
        c->unread = sqlite3_column_int(query, 5);
    }
    return listed(r, query, &list, count, (void **)out);
}

int records_text_count(struct records *r, const char *number)
{
    return number_from(r, ask(r, "SELECT count(*) FROM texts WHERE thread=?", "i", thread(r, number)), -1);
}

bool records_text(struct records *r, const char *number, int back, struct sms *out)
{
    sqlite3_stmt *query = ask(r, "SELECT id, time, state, text FROM texts WHERE thread=?"
                              " ORDER BY id DESC LIMIT 1 OFFSET ?", "ii", thread(r, number), (int64_t)back);
    bool found = row(query);
    if (found) {
        out->id = sqlite3_column_int64(query, 0);
        out->when = sqlite3_column_int64(query, 1);
        out->state = sqlite3_column_int(query, 2);
        copy(out->text, sizeof out->text, query, 3);
    }
    finish(r, query);
    return found;
}

void records_draft(struct records *r, const char *number, char out[PHONE_TEXT])
{
    sqlite3_stmt *query = ask(r, "SELECT draft FROM threads WHERE id=?", "i", thread(r, number));
    *out = 0;
    if (row(query)) copy(out, PHONE_TEXT, query, 0);
    finish(r, query);
}

// Calls

int64_t records_call_begin(struct records *r, const char *number, enum record_kind kind, int64_t when)
{
    bool ok = RUN(r, "INSERT INTO calls(number,time,kind,path) VALUES(?,?,?,'?')", "sii",
                  number, when, (int64_t)kind);
    return ok ? sqlite3_last_insert_rowid(r->db) : 0;
}

bool records_call_path(struct records *r, int64_t id, const char *path)
{
    return RUN(r, "UPDATE calls SET path=? WHERE id=?", "si", path, id);
}

bool records_call_answered(struct records *r, int64_t id, enum record_kind kind, int64_t since)
{
    return RUN(r, "UPDATE calls SET kind=?, since=? WHERE id=?", "iii", (int64_t)kind, since, id);
}

bool records_call_end(struct records *r, int64_t id, enum record_kind kind, int seconds)
{
    bool ok = begin(r) &&
        RUN(r, "UPDATE calls SET kind=?, seconds=?, seen=?, path='' WHERE id=?", "iiii", (int64_t)kind,
            (int64_t)seconds, (int64_t)(kind != RECORD_MISSED), id) &&
        RUN(r, "DELETE FROM calls WHERE id<=(SELECT id FROM calls ORDER BY id DESC LIMIT 1 OFFSET ?)",
            "i", (int64_t)RECORDS_CALLS);
    return commit(r, ok);
}

bool records_call_find(struct records *r, const char *path, struct records_call *out)
{
    // An empty path asks for any call that's still open.
    sqlite3_stmt *query = ask(r, "SELECT id, since, kind, number FROM calls"
                              " WHERE path<>'' AND (path=?1 OR ?1='') ORDER BY id DESC LIMIT 1", "s", path);
    bool found = row(query);
    if (found) {
        out->id = sqlite3_column_int64(query, 0);
        out->since = sqlite3_column_int64(query, 1);
        out->kind = sqlite3_column_int(query, 2);
        copy(out->number, sizeof out->number, query, 3);
    }
    finish(r, query);
    return found;
}

bool records_calls_close(struct records *r, const int64_t except[RECORDS_OPEN])
{
    return RUN(r, "UPDATE calls SET path='', seen=kind<>? WHERE path<>'' AND id NOT IN (?,?,?,?,?)", "iiiiii",
               (int64_t)RECORD_MISSED, except[0], except[1], except[2], except[3], except[4]) &&
           sqlite3_changes(r->db) > 0;
}

bool records_calls_seen(struct records *r, int64_t id)
{
    return RUN(r, "UPDATE calls SET seen=1 WHERE seen=0 AND (?1=0 OR (id<=?1 AND"
               " number=(SELECT number FROM calls WHERE id=?1)))", "i", id);
}

bool records_call_delete(struct records *r, int64_t id)
{
    return RUN(r, "DELETE FROM calls WHERE path='' AND (id=?1 OR ?1=0)", "i", id);
}

int records_call_count(struct records *r)
{
    return number_from(r, ask(r, "SELECT count(*) FROM calls WHERE path=''", ""), -1);
}

int records_missed(struct records *r)
{
    return number_from(r, ask(r, "SELECT count(*) FROM calls WHERE seen=0", ""), -1);
}

int records_calls(struct records *r, int first, struct call_record *out, int max)
{
    int n = 0;
    sqlite3_stmt *query = ask(r, "SELECT id, time, kind, seconds, seen, number FROM calls WHERE path=''"
                              " ORDER BY id DESC LIMIT ? OFFSET ?", "ii", (int64_t)max, (int64_t)first);
    for (; row(query); ++n) {
        struct call_record *c = &out[n];
        *c = (struct call_record){.id = sqlite3_column_int64(query, 0), .when = sqlite3_column_int64(query, 1),
                                  .kind = sqlite3_column_int(query, 2), .seconds = sqlite3_column_int(query, 3),
                                  .seen = sqlite3_column_int(query, 4)};
        copy(c->number, sizeof c->number, query, 5);
    }
    finish(r, query);
    return n;
}
