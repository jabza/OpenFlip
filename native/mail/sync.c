#define _GNU_SOURCE
#include "sync.h"
#include "text.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum {
    FIRST = 50,              // Mails that a new folder starts with, and that each step into the past adds
    KEEP = 500,              // In one folder. Older ones come back from the server.
    FRESH = 200,             // With more new ones than this the folder begins anew.
    PARTS = 40, FILES = 20,
    TEXT_MOST = 160 << 10,   // Bytes of a text that are fetched
    LOGO = 30000,            // A picture within the page that is smaller isn't worth a row.
    CHUNK = 192 << 10, FILE_MOST = 30 << 20, SEND_MOST = 24 << 20
};
enum { OP_READ, OP_UNREAD, OP_MOVED, OP_DELETED };

// --- secrets ---

static bool secret_path(char *out, size_t size, int64_t account)
{
    mkdir(MAIL_FOLDER "/keys", 0700);
    return snprintf(out, size, MAIL_FOLDER "/keys/%" PRId64, account) < (int)size;
}
bool sync_secret(int64_t account, char *out, size_t size)
{
    char path[200];
    *out = 0;
    if (!secret_path(path, sizeof path, account)) return false;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t n = fd >= 0 ? read(fd, out, size - 1) : -1;
    if (fd >= 0) close(fd);
    out[n > 0 ? n : 0] = 0;
    return n > 0;
}
bool sync_secret_save(int64_t account, const char *secret)
{
    char path[200], fresh[210];
    if (!secret_path(path, sizeof path, account)) return false;
    if (!secret) return !unlink(path) || errno == ENOENT;
    snprintf(fresh, sizeof fresh, "%s.new", path);
    int fd = open(fresh, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    size_t n = strlen(secret);
    bool good = write(fd, secret, n) == (ssize_t)n && !fsync(fd);
    close(fd);
    if (!good || rename(fresh, path)) return unlink(fresh), false;
    return true;
}

// --- accounts ---

void sync_close(struct sync *s)
{
    if (s->open) imap_close(&s->imap);
    s->open = false;
    s->folder = -1;
    web_close(&s->web);
}

bool sync_account(struct sync *s, int64_t id)
{
    if (s->account != id) sync_close(s);
    sqlite3_stmt *q = store_ask(s->store, "SELECT kind, address, name, user, imap, smtp, dav, home FROM accounts WHERE id=?", "i", id);
    bool there = store_row(q);
    s->account = there ? id : 0;
    if (there) {
        s->kind = (enum mail_kind)sqlite3_column_int(q, 0);
        STORE_TEXT(s->address, q, 1);
        STORE_TEXT(s->name, q, 2);
        STORE_TEXT(s->user, q, 3);
        STORE_TEXT(s->server, q, 4);
        STORE_TEXT(s->smtp, q, 5);
        STORE_TEXT(s->dav, q, 6);
        STORE_TEXT(s->home, q, 7);
        sync_secret(id, s->secret, sizeof s->secret);
    }
    store_done(s->store, q);
    return there;
}

static enum mail_trouble trouble_of(const struct imap *m)
{
    return m->wire.why == WIRE_UNSAFE ? MAIL_REFUSED : MAIL_OFFLINE;
}
static enum mail_trouble result(struct sync *s, enum imap_result did)
{
    if (did == IMAP_OK) return MAIL_FINE;
    if (did == IMAP_NO) return MAIL_REFUSED;
    enum mail_trouble why = trouble_of(&s->imap);
    sync_close(s);
    return why;
}

static enum mail_trouble sign_in(struct sync *s)
{
    enum imap_result did = imap_open(&s->imap, s->server, s->user, s->secret);
    if (did == IMAP_OK) return s->open = true, MAIL_FINE;
    enum mail_trouble why = did == IMAP_LOST ? trouble_of(&s->imap) :
        // These say that it's busy, not that the password is wrong.
        strcasestr(s->imap.said, "[UNAVAILABLE]") || strcasestr(s->imap.said, "[INUSE]") || strcasestr(s->imap.said, "[LIMIT]") ||
        strcasestr(s->imap.said, "too many") ? MAIL_OFFLINE : MAIL_SIGN_IN;
    imap_close(&s->imap);
    return why;
}

enum mail_trouble sync_try(struct sync *s)
{
    sync_close(s);
    enum mail_trouble why = sign_in(s);
    if (why != MAIL_FINE) return why;
    switch (smtp_send(s->smtp, s->user, s->secret, NULL)) {
    case SMTP_SENT: return MAIL_FINE;
    case SMTP_SIGN_IN: return MAIL_SIGN_IN;
    default: return MAIL_REFUSED;
    }
}

static void list_reply(struct imap *m, const struct node *n, void *ctx)
{
    struct { int rank; char name[300]; } *best = ctx;
    if (!node_is(n, "LIST")) return;
    const struct node *flags = node_next(m, n), *name = node_next(m, node_next(m, flags));
    const char *remote = node_text(name), *leaf = remote;
    for (const char *c = remote; *c; ++c) if ((*c == '/' || *c == '.') && c[1]) leaf = c + 1;
    static const struct { enum mail_folder role; int rank; const char *flag; } special[] = {
        { MAIL_SENT, 9, "\\Sent" }, { MAIL_TRASH, 9, "\\Trash" }, { MAIL_SPAM, 9, "\\Junk" }, { MAIL_ARCHIVE, 9, "\\Archive" }, { MAIL_ARCHIVE, 8, "\\All" }
    };
    static const struct { enum mail_folder role; const char *name; } usual[] = {
        { MAIL_SENT, "Sent" }, { MAIL_SENT, "Sent Items" }, { MAIL_SENT, "Sent Messages" }, { MAIL_SENT, "Gesendet" }, { MAIL_SENT, "Gesendete Objekte" },
        { MAIL_TRASH, "Trash" }, { MAIL_TRASH, "Deleted Items" }, { MAIL_TRASH, "Deleted Messages" }, { MAIL_TRASH, "Papierkorb" },
        { MAIL_SPAM, "Spam" }, { MAIL_SPAM, "Junk" }, { MAIL_SPAM, "Junk E-mail" }, { MAIL_SPAM, "Bulk Mail" }, { MAIL_ARCHIVE, "Archive" }, { MAIL_ARCHIVE, "Archives" }, { MAIL_ARCHIVE, "Archiv" }
    };
    int role = -1, rank = 0;
    bool closed = false;
    for (const struct node *f = node_child(m, flags); f; f = node_next(m, f)) {
        closed |= node_is(f, "\\Noselect") || node_is(f, "\\NonExistent");
        for (size_t i = 0; i < sizeof special / sizeof *special; ++i)
            if (node_is(f, special[i].flag) && special[i].rank > rank) role = special[i].role, rank = special[i].rank;
    }
    for (size_t i = 0; role < 0 && i < sizeof usual / sizeof *usual; ++i)
        if (!strcasecmp(leaf, usual[i].name)) role = usual[i].role, rank = leaf == remote ? 2 : 1;
    if (closed || role < 0 || rank <= best[role].rank || strlen(remote) >= sizeof best->name) return;
    best[role].rank = rank;
    strcpy(best[role].name, remote);
}

static enum mail_trouble find_folders(struct sync *s)
{
    struct { int rank; char name[300]; } *best = calloc(MAIL_FOLDERS, sizeof *best);
    if (!best) return MAIL_FULL;
    best[MAIL_INBOX].rank = 99;
    strcpy(best[MAIL_INBOX].name, "INBOX");
    enum mail_trouble why = result(s, imap_do(&s->imap, list_reply, best, "LIST \"\" \"*\""));
    store_begin(s->store);
    for (int i = 0; i < MAIL_FOLDERS && why == MAIL_FINE; ++i)
        if (best[i].rank) store_run(s->store, "INSERT INTO folders(account, role, remote) VALUES(?,?,?) ON CONFLICT(account, role) DO UPDATE SET remote=excluded.remote",
                                    "iis", s->account, (int64_t)i, best[i].name);
    store_commit(s->store, why == MAIL_FINE);
    free(best);
    return why;
}

enum mail_trouble sync_join(struct sync *s)
{
    if (s->open && s->imap.wire.curl) return MAIL_FINE;
    sync_close(s);
    enum mail_trouble why = sign_in(s);
    if (why == MAIL_FINE && !store_number(s->store, 0, "SELECT count(*) FROM folders WHERE account=?", "i", s->account)) why = find_folders(s);
    return why;
}

static bool remote_folder(struct sync *s, enum mail_folder role, char *out, size_t size)
{
    sqlite3_stmt *q = store_ask(s->store, "SELECT remote FROM folders WHERE account=? AND role=?", "ii", s->account, (int64_t)role);
    bool there = store_row(q);
    if (there) store_text(out, size, q, 0);
    store_done(s->store, q);
    return there;
}

struct selected { int64_t exists, validity, next, highest; };
static void select_reply(struct imap *m, const struct node *n, void *ctx)
{
    struct selected *s = ctx;
    const char *said = node_text(node_next(m, n));
    if (!strcasecmp(said, "EXISTS")) s->exists = atoll(n->s);
    else if (node_is(n, "OK")) {
        sscanf(said, "[UIDVALIDITY %" SCNd64, &s->validity);
        sscanf(said, "[UIDNEXT %" SCNd64, &s->next);
        sscanf(said, "[HIGHESTMODSEQ %" SCNd64, &s->highest);
    }
}
static enum mail_trouble choose(struct sync *s, enum mail_folder role, struct selected *out)
{
    char remote[300], name[620];
    struct selected found = {0};
    enum mail_trouble why = sync_join(s);
    if (why != MAIL_FINE) return why;
    if (!out && s->folder == (int)role) return MAIL_FINE;
    if (!remote_folder(s, role, remote, sizeof remote)) return MAIL_REFUSED;
    s->folder = -1;
    enum imap_result did = imap_do(&s->imap, select_reply, &found, "SELECT %s", imap_quote(name, sizeof name, remote));
    // A line that was quiet for long may be gone without a word. Once more on a new one.
    if (did == IMAP_LOST) {
        sync_close(s);
        if ((why = sync_join(s)) != MAIL_FINE) return why;
        did = imap_do(&s->imap, select_reply, &found, "SELECT %s", name);
    }
    if (did == IMAP_OK) {
        s->folder = (int)role;
        if (store_number(s->store, 0, "SELECT validity FROM folders WHERE account=? AND role=?", "ii", s->account, (int64_t)role) != found.validity) {
            // All the numbers mean other mails now.
            store_begin(s->store);
            store_run(s->store, "DELETE FROM ops WHERE account=?1 AND kind<4 AND item IN (SELECT id FROM mails WHERE account=?1 AND kept=?2)", "ii", s->account, (int64_t)role);
            store_run(s->store, "DELETE FROM mails WHERE account=? AND kept=?", "ii", s->account, (int64_t)role);
            store_run(s->store, "UPDATE folders SET validity=?, next=0, highest=0, more=1 WHERE account=? AND role=?", "iii", found.validity, s->account, (int64_t)role);
            store_commit(s->store, true);
        }
    }
    if (did == IMAP_NO) store_run(s->store, "DELETE FROM folders WHERE account=? AND validity=0", "i", s->account); // Look for them again.
    if (out) *out = found;
    return result(s, did);
}

// --- lists of mails ---

static int64_t date_of(const char *s)
{
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char month[4];
    struct tm t = {0};
    int zone = 0, n = sscanf(s, " %d-%3s-%d %d:%d:%d %d", &t.tm_mday, month, &t.tm_year, &t.tm_hour, &t.tm_min, &t.tm_sec, &zone);
    const char *at = n >= 6 ? strcasestr(months, month) : NULL;
    if (!at) return (int64_t)time(NULL) * 1000;
    t.tm_mon = (int)(at - months) / 3;
    t.tm_year -= 1900;
    return ((int64_t)timegm(&t) - (zone / 100 * 60 + zone % 100) * 60) * 1000;
}

struct listing {
    struct sync *s;
    enum mail_folder role;
    int64_t after, lowest, highest;  // Only numbers above after are new.
    int count;
    bool first;                      // Nothing of it is news.
    int64_t sequence;
};

static void read_person(const struct imap *m, const struct node *list, char *name, size_t name_size, char *address, size_t size)
{
    const char *raw = node_text(node_at(m, list, 0)), *box = node_text(node_at(m, list, 2)), *host = node_text(node_at(m, list, 3));
    mime_header(name, name_size, raw, strlen(raw));
    char whole[300];
    snprintf(whole, sizeof whole, *host ? "%s@%s" : "%s", box, host);
    mime_header(address, size, whole, strlen(whole));
}

static void meet(struct store *db, const char *name, const char *address, int64_t when, int times)
{
    static const char *const nobody[] = { "noreply", "no-reply", "no_reply", "donotreply", "do-not-reply", "mailer-daemon", "bounce" };
    if (!strchr(address, '@')) return;
    for (size_t i = 0; i < sizeof nobody / sizeof *nobody; ++i) if (strcasestr(address, nobody[i])) return;
    store_run(db, "INSERT INTO people(address, name, times, last) VALUES(?1,?2,?3,?4) ON CONFLICT(address) DO UPDATE SET times=times+?3,"
                  " last=max(last, ?4), name=CASE WHEN ?2='' THEN name ELSE ?2 END", "ssii", address, name, (int64_t)times, when);
}

static void sort_parts(struct store *db, int64_t mail, const struct part *parts, int count)
{
    bool have[3] = {0};
    int files = 0;
    for (int i = 0; i < count; ++i) {
        const struct part *p = &parts[i];
        int what = !strcmp(p->type, "text/plain") ? 0 : !strcmp(p->type, "text/html") ? 1 : !strcmp(p->type, "text/calendar") ? 2 : -1;
        if (what >= 0 && !have[what] && (!p->attached || what == 2)) {
            have[what] = true;
            store_run(db, "INSERT INTO sources(mail, what, part, charset, encoding, size) VALUES(?,?,?,?,?,?)", "iisssi",
                      mail, (int64_t)what, p->number, p->charset, p->encoding, p->size);
            continue;
        }
        bool named = *p->name || p->attached, picture = !strncmp(p->type, "image/", 6);
        if (what >= 0 && !named) continue;               // A mailing list's own lines at the end
        if (what == 2 || (!strcmp(p->type, "application/ics") && have[2])) continue; // The same invitation once more
        if (!strncmp(p->type, "application/", 12) && (strstr(p->type, "signature") || strstr(p->type, "pkcs7"))) continue;
        if (picture && p->related && !p->attached && p->size < LOGO) continue;
        if (files == FILES) break;
        char name[96];
        COPY(name, p->name);
        if (!*name) COPY(name, picture ? "Picture" : !strcmp(p->type, "application/pdf") ? "Document.pdf" : "File");
        for (char *c = name; *c; ++c) if (*c == '/' || (unsigned char)*c < ' ') *c = '_';
        if (*name == '.') *name = '_';
        int64_t size = !strcmp(p->encoding, "base64") ? p->size / 78 * 57 + p->size % 78 * 3 / 4 : p->size;
        store_run(db, "INSERT INTO files(mail, n, part, name, type, encoding, size) VALUES(?,?,?,?,?,?,?)", "iissssi",
                  mail, (int64_t)files++, p->number, name, p->type, p->encoding, size);
    }
    // A mail with only files has nothing more to wait for.
    if (!have[0] && !have[1] && !have[2]) {
        store_run(db, "INSERT INTO texts(mail, text) VALUES(?, '')", "i", mail);
        store_run(db, "UPDATE mails SET text_is=? WHERE id=?", "ii", (int64_t)MAIL_HERE, mail);
    }
}

static void fetch_reply(struct imap *m, const struct node *n, void *ctx)
{
    struct listing *l = ctx;
    const struct node *list = node_next(m, node_next(m, n));
    if (!node_is(node_next(m, n), "FETCH")) return;
    const struct node *envelope = node_value(m, list, "ENVELOPE");
    int64_t uid = atoll(node_text(node_value(m, list, "UID")));
    if (!envelope || uid <= l->after) return;
    struct store *db = l->s->store;
    store_batch(db);
    if (!l->lowest || uid < l->lowest) l->lowest = uid;
    if (uid > l->highest) l->highest = uid;
    ++l->count;
    bool seen = false, gone = false;
    for (const struct node *f = node_child(m, node_value(m, list, "FLAGS")); f; f = node_next(m, f)) seen |= node_is(f, "\\Seen"), gone |= node_is(f, "\\Deleted");
    if (gone || store_number(db, 0, "SELECT 1 FROM mails WHERE account=? AND kept=? AND uid=?", "iii", l->s->account, (int64_t)l->role, uid)) return;

    int64_t when = date_of(node_text(node_value(m, list, "INTERNALDATE")));
    char subject[MAIL_SUBJECT], name[MAIL_NAME] = "", address[MAIL_ADDRESS] = "", all[MAIL_TO] = "";
    const char *raw = node_text(node_at(m, envelope, 1));
    mime_header(subject, sizeof subject, raw, strlen(raw));
    read_person(m, node_at(m, node_at(m, envelope, 2), 0), name, sizeof name, address, sizeof address);
    if (l->role == MAIL_INBOX) meet(db, name, address, when, 1);
    int others = 0;
    bool mine = false;
    for (int field = 5; field <= 6; ++field) { // To and Cc
        for (const struct node *one = node_at(m, node_at(m, envelope, field), 0); one; one = node_next(m, one)) {
            char who[MAIL_NAME], where[MAIL_ADDRESS];
            read_person(m, one, who, sizeof who, where, sizeof where);
            if (!*where) continue;
            for (char *c = who; *c; ++c) if (strchr(",<>\"", *c)) *c = ' ';
            size_t used = strlen(all);
            if (used + strlen(who) + strlen(where) + 6 < sizeof all)
                snprintf(all + used, sizeof all - used, *who ? "%s%s <%s>" : "%s%s%s", used ? ", " : "", who, where);
            if (!strcasecmp(where, l->s->address)) mine = true;
            ++others;
            if (l->role == MAIL_SENT) meet(db, who, where, when, 3);
        }
    }
    if (l->role == MAIL_SENT) {
        struct mail_person first = {0};
        if (mime_address(all, 0, first.name, sizeof first.name, first.address, sizeof first.address)) {
            COPY(name, first.name);
            COPY(address, first.address);
        }
    }
    sqlite3_stmt *q = store_ask(db, "INSERT INTO mails(account, role, kept, uid, time, unread, many, name, address, recipients, subject, message, parent)"
        " VALUES(?1,?2,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12)", "iiiiiissssss", l->s->account, (int64_t)l->role, uid, when, (int64_t)!seen,
        (int64_t)(others > 1 || (others && !mine)), name, address, all, subject, node_text(node_at(m, envelope, 9)), node_text(node_at(m, envelope, 8)));
    if (!store_finish(db, q)) return;
    int64_t id = sqlite3_last_insert_rowid(db->db);
    struct part *parts = calloc(PARTS, sizeof *parts);
    if (parts) sort_parts(db, id, parts, imap_parts(m, node_value(m, list, "BODYSTRUCTURE"), parts, PARTS));
    free(parts);
    if (!seen && !l->first && l->role == MAIL_INBOX) {
        ++l->s->arrived;
        l->s->newest = id;
    }
}
#define WHAT "(UID FLAGS INTERNALDATE ENVELOPE BODYSTRUCTURE)"

// Marks who is still there and whether it was read, by number. Then the rest is gone.
static void flags_reply(struct imap *m, const struct node *n, void *ctx)
{
    struct sync *s = ctx;
    const struct node *list = node_next(m, node_next(m, n));
    if (!node_is(node_next(m, n), "FETCH")) return;
    bool seen = false, gone = false;
    int64_t uid = atoll(node_text(node_value(m, list, "UID")));
    for (const struct node *f = node_child(m, node_value(m, list, "FLAGS")); f; f = node_next(m, f)) seen |= node_is(f, "\\Seen"), gone |= node_is(f, "\\Deleted");
    if (uid && !gone) store_run(s->store, "INSERT OR REPLACE INTO temp.there(uid, seen) VALUES(?,?)", "ii", uid, (int64_t)seen);
}

static void forget_mails(struct sync *s, const char *which, int64_t role)
{
    // Their files go first, while it's still known which they are.
    char sql[600];
    snprintf(sql, sizeof sql, "SELECT DISTINCT mail FROM files WHERE path!='' AND mail IN (SELECT id FROM mails WHERE account=?1 AND kept=?2 AND %s)", which);
    sqlite3_stmt *q = store_ask(s->store, sql, "ii", s->account, role);
    while (store_row(q)) sync_remove_files(sqlite3_column_int64(q, 0));
    store_done(s->store, q);
    snprintf(sql, sizeof sql, "DELETE FROM mails WHERE account=?1 AND kept=?2 AND %s", which);
    store_run(s->store, sql, "ii", s->account, role);
}

static enum mail_trouble compare(struct sync *s, int64_t role, int64_t lowest, bool any)
{
    store_run(s->store, "CREATE TEMP TABLE IF NOT EXISTS there(uid INTEGER PRIMARY KEY, seen INTEGER NOT NULL)", "");
    store_run(s->store, "DELETE FROM temp.there", "");
    enum mail_trouble why = !any ? MAIL_FINE : result(s, imap_do(&s->imap, flags_reply, s, "UID FETCH %" PRId64 ":* (UID FLAGS)", lowest));
    if (why != MAIL_FINE) return why;
    store_begin(s->store);
    // What was changed here and isn't there yet stays as the owner left it.
#define QUIET "id NOT IN (SELECT item FROM ops WHERE kind<4)"
    forget_mails(s, "uid IS NOT NULL AND uid NOT IN (SELECT uid FROM temp.there) AND " QUIET, role);
    store_run(s->store, "UPDATE mails SET unread=(SELECT NOT seen FROM temp.there t WHERE t.uid=mails.uid) WHERE account=? AND kept=?"
                        " AND uid IN (SELECT uid FROM temp.there) AND unread=(SELECT seen FROM temp.there t WHERE t.uid=mails.uid) AND " QUIET, "ii", s->account, role);
    store_commit(s->store, true);
    return MAIL_FINE;
}

enum mail_trouble sync_folder(struct sync *s, enum mail_folder role)
{
    struct selected now;
    s->arrived = 0;
    s->newest = 0;
    if (role == MAIL_DRAFTS) return MAIL_FINE;
    enum mail_trouble why = sync_ops(s);
    if (why == MAIL_FINE) why = choose(s, role, &now);
    if (why != MAIL_FINE) return why;
    struct store *db = s->store;
    sqlite3_stmt *q = store_ask(db, "SELECT next, highest FROM folders WHERE account=? AND role=?", "ii", s->account, (int64_t)role);
    int64_t next = 0, highest = 0;
    if (store_row(q)) next = sqlite3_column_int64(q, 0), highest = sqlite3_column_int64(q, 1);
    store_done(db, q);
    if (next && highest && highest == now.highest && next == now.next) return MAIL_FINE; // Nothing at all happened there.

    int64_t last = store_number(db, 0, "SELECT max(uid) FROM mails WHERE account=? AND kept=?", "ii", s->account, (int64_t)role);
    if (next && last < next - 1) last = next - 1; // The newest ones may have been moved away.
    int64_t lowest = store_number(db, 0, "SELECT min(uid) FROM mails WHERE account=? AND kept=?", "ii", s->account, (int64_t)role);
    if (next && now.next - next > FRESH) {
        store_begin(db);
        forget_mails(s, QUIET, role);
        store_commit(db, true);
        next = last = lowest = 0;
    }
    if (lowest) {
        why = compare(s, role, lowest, now.exists);
        if (why != MAIL_FINE) return why;
    }
    struct listing l = { .s = s, .role = role, .after = last, .first = !next };
    if (now.exists && (!now.next || now.next - 1 > last)) {
        enum imap_result did = next ?
            imap_do(&s->imap, fetch_reply, &l, "UID FETCH %" PRId64 ":* " WHAT, last + 1) :
            imap_do(&s->imap, fetch_reply, &l, "FETCH %" PRId64 ":* " WHAT, now.exists > FIRST ? now.exists - FIRST + 1 : 1);
        store_pause(db); // What came is good, even if the line broke.
        why = result(s, did);
        if (why != MAIL_FINE) return why;
    }
    int64_t known = now.next ? now.next : (l.highest ? l.highest : last) + 1;
    store_begin(db);
    store_run(db, "UPDATE folders SET next=?, highest=? WHERE account=? AND role=?", "iiii", known, now.highest, s->account, (int64_t)role);
    if (!next) store_run(db, "UPDATE folders SET more=? WHERE account=? AND role=?", "iii", (int64_t)(now.exists > FIRST), s->account, (int64_t)role);
    if (store_number(db, 0, "SELECT count(*) FROM mails WHERE account=? AND kept=?", "ii", s->account, (int64_t)role) > KEEP) {
        char old[200];
        snprintf(old, sizeof old, "uid<(SELECT uid FROM mails WHERE account=?1 AND kept=?2 AND uid NOT NULL ORDER BY uid DESC LIMIT 1 OFFSET %d) AND " QUIET, KEEP - 1);
        forget_mails(s, old, role);
        store_run(db, "UPDATE folders SET more=1 WHERE account=? AND role=?", "ii", s->account, (int64_t)role);
    }
    store_commit(db, true);
    return MAIL_FINE;
}

static void sequence_reply(struct imap *m, const struct node *n, void *ctx)
{
    if (node_is(node_next(m, n), "FETCH")) *(int64_t *)ctx = atoll(n->s);
}
enum mail_trouble sync_older(struct sync *s, enum mail_folder role)
{
    struct selected now;
    enum mail_trouble why = choose(s, role, &now);
    if (why != MAIL_FINE) return why;
    struct store *db = s->store;
    int64_t lowest = store_number(db, 0, "SELECT min(uid) FROM mails WHERE account=? AND kept=?", "ii", s->account, (int64_t)role), place = now.exists + 1;
    if (lowest) {
        place = 0;
        why = result(s, imap_do(&s->imap, sequence_reply, &place, "UID FETCH %" PRId64 " (UID)", lowest));
        if (why != MAIL_FINE) return why;
        if (!place) return sync_folder(s, role); // It's gone there. That sorts it out.
    }
    struct listing l = { .s = s, .role = role, .first = true };
    int64_t from = place - FIRST > 1 ? place - FIRST : 1;
    if (place > 1) {
        enum imap_result did = imap_do(&s->imap, fetch_reply, &l, "FETCH %" PRId64 ":%" PRId64 " " WHAT, from, place - 1);
        store_pause(db);
        why = result(s, did);
    }
    if (why == MAIL_FINE) store_run(db, "UPDATE folders SET more=? WHERE account=? AND role=?", "iii", (int64_t)(from > 1), s->account, (int64_t)role);
    return why;
}

// --- what was done here ---

static void copied_reply(struct imap *m, const struct node *n, void *ctx)
{
    const char *at = node_is(n, "OK") ? strcasestr(node_text(node_next(m, n)), "[COPYUID ") : NULL;
    int64_t from, to;
    if (at && sscanf(at + 9, "%*s %" SCNd64 " %" SCNd64, &from, &to) == 2) *(int64_t *)ctx = to;
}

static enum mail_trouble move_there(struct sync *s, int64_t mail, int64_t uid, enum mail_folder from, enum mail_folder to)
{
    char remote[300], name[620];
    int64_t fresh = 0;
    enum mail_trouble why = MAIL_FINE;
    if (!remote_folder(s, to, remote, sizeof remote)) {
        // A provider without such a folder gets one.
        static const char *const names[] = { [MAIL_ARCHIVE] = "Archive", [MAIL_SPAM] = "Junk", [MAIL_TRASH] = "Trash" };
        const char *fresh_name = to < MAIL_FOLDERS ? names[to] : NULL;
        if (!fresh_name) return MAIL_REFUSED;
        why = result(s, imap_do(&s->imap, NULL, NULL, "CREATE \"%s\"", fresh_name));
        if (why != MAIL_FINE) return why;
        store_run(s->store, "INSERT INTO folders(account, role, remote) VALUES(?,?,?)", "iis", s->account, (int64_t)to, fresh_name);
        COPY(remote, fresh_name);
    }
    imap_quote(name, sizeof name, remote);
    enum imap_result did;
    if (s->imap.move) did = imap_do(&s->imap, copied_reply, &fresh, "UID MOVE %" PRId64 " %s", uid, name);
    else {
        did = imap_do(&s->imap, copied_reply, &fresh, "UID COPY %" PRId64 " %s", uid, name);
        if (did == IMAP_OK) {
            // The final answer carries the new number here.
            const char *at = strcasestr(s->imap.line.data, "[COPYUID ");
            if (at) sscanf(at + 9, "%*s %*s %" SCNd64, &fresh);
            did = imap_do(&s->imap, NULL, NULL, "UID STORE %" PRId64 " +FLAGS.SILENT (\\Deleted)", uid);
            if (did == IMAP_OK) did = s->imap.uidplus ? imap_do(&s->imap, NULL, NULL, "UID EXPUNGE %" PRId64, uid) : imap_do(&s->imap, NULL, NULL, "EXPUNGE");
        }
    }
    if (did != IMAP_OK) return result(s, did);
    (void)from;
    // Without its new number it would come twice, so the next look at that folder brings it.
    bool known = fresh && !store_number(s->store, 0, "SELECT 1 FROM mails WHERE account=? AND kept=? AND uid=?", "iii", s->account, (int64_t)to, fresh);
    if (known) store_run(s->store, "UPDATE mails SET kept=?, uid=? WHERE id=?", "iii", (int64_t)to, fresh, mail);
    else {
        sync_remove_files(mail);
        store_run(s->store, "DELETE FROM mails WHERE id=?", "i", mail);
    }
    return MAIL_FINE;
}

enum mail_trouble sync_ops(struct sync *s)
{
    for (;;) {
        sqlite3_stmt *q = store_ask(s->store, "SELECT o.id, o.kind, o.target, o.item, m.uid, m.kept, o.tries FROM ops o LEFT JOIN mails m ON m.id=o.item"
                                              " WHERE o.account=? AND o.kind<4 ORDER BY o.id LIMIT 1", "i", s->account);
        if (!store_row(q)) return store_done(s->store, q), MAIL_FINE;
        int64_t op = sqlite3_column_int64(q, 0), target = sqlite3_column_int64(q, 2), mail = sqlite3_column_int64(q, 3), uid = sqlite3_column_int64(q, 4);
        int kind = sqlite3_column_int(q, 1), kept = sqlite3_column_int(q, 5), tries = sqlite3_column_int(q, 6);
        store_done(s->store, q);
        enum mail_trouble why = MAIL_FINE;
        if (uid) {
            why = choose(s, (enum mail_folder)kept, NULL);
            if (why == MAIL_FINE) {
                if (kind == OP_MOVED) why = move_there(s, mail, uid, (enum mail_folder)kept, (enum mail_folder)target);
                else why = result(s, imap_do(&s->imap, NULL, NULL, "UID STORE %" PRId64 " %cFLAGS.SILENT (%s)", uid, kind == OP_UNREAD ? '-' : '+',
                                             kind == OP_DELETED ? "\\Deleted" : "\\Seen"));
                if (why == MAIL_FINE && kind == OP_DELETED) {
                    why = result(s, s->imap.uidplus ? imap_do(&s->imap, NULL, NULL, "UID EXPUNGE %" PRId64, uid) : imap_do(&s->imap, NULL, NULL, "EXPUNGE"));
                    if (why == MAIL_FINE) store_run(s->store, "DELETE FROM mails WHERE id=?", "i", mail);
                }
            }
        }
        if (why == MAIL_OFFLINE || why == MAIL_SIGN_IN) return why;
        // The server doesn't want it. After three times the mail goes back to where it is there.
        if (why != MAIL_FINE && tries < 2) {
            store_run(s->store, "UPDATE ops SET tries=tries+1 WHERE id=?", "i", op);
            return why;
        }
        if (why != MAIL_FINE) store_run(s->store, "UPDATE mails SET role=kept WHERE id=?", "i", mail);
        store_run(s->store, "DELETE FROM ops WHERE id=?", "i", op);
    }
}

// --- texts ---

struct piece { const char *part; struct text bytes; bool there; };
static void piece_reply(struct imap *m, const struct node *n, void *ctx)
{
    struct piece *p = ctx;
    if (!node_is(node_next(m, n), "FETCH")) return;
    const struct node *value = node_value(m, node_next(m, node_next(m, n)), "BODY");
    if (!value) return;
    p->there = value->kind == NODE_STRING;
    if (p->there) text_add(&p->bytes, value->s, value->size);
}

static size_t decode(char *bytes, size_t size, const char *encoding)
{
    return !strcmp(encoding, "base64") ? mime_base64(bytes, size) : !strcmp(encoding, "quoted-printable") ? mime_quoted(bytes, size) : size;
}

struct link_list { struct store *store; int64_t mail; int n; };
static void keep_link(void *ctx, const char *text, const char *url)
{
    struct link_list *l = ctx;
    if (strlen(url) >= MAIL_URL || store_number(l->store, 0, "SELECT 1 FROM links WHERE mail=? AND url=?", "is", l->mail, url)) return;
    char shown[64];
    COPY(shown, text);
    store_run(l->store, "INSERT INTO links(mail, n, text, url) VALUES(?,?,?,?)", "iiss", l->mail, (int64_t)l->n++, shown, url);
}

// A plain text that is mostly addresses, or only says to look at the page.
static bool poor(const struct text *t)
{
    size_t inside = 0;
    for (const char *s = t->data; s && (s = strcasestr(s, "http")); ) {
        size_t n = strcspn(s, " \n>)");
        inside += n;
        s += n ? n : 4;
    }
    return t->size < 20 || inside * 3 > t->size;
}

enum mail_trouble sync_text(struct sync *s, int64_t mail)
{
    struct store *db = s->store;
    sqlite3_stmt *q = store_ask(db, "SELECT uid, kept, text_is FROM mails WHERE id=?", "i", mail);
    int64_t uid = 0;
    int kept = 0, is = MAIL_HERE;
    if (store_row(q)) uid = sqlite3_column_int64(q, 0), kept = sqlite3_column_int(q, 1), is = sqlite3_column_int(q, 2);
    store_done(db, q);
    if (!uid || is == MAIL_HERE) return MAIL_FINE;
    enum mail_trouble why = choose(s, (enum mail_folder)kept, NULL);

    struct text made = {0}, page = {0}, invite = {0};
    bool got = false;
    struct source { int what; char part[24], charset[40], encoding[20]; int64_t size; } sources[3];
    int count = 0;
    q = store_ask(db, "SELECT what, part, charset, encoding, size FROM sources WHERE mail=? ORDER BY what", "i", mail);
    while (count < 3 && store_row(q)) {
        struct source *o = &sources[count++];
        o->what = sqlite3_column_int(q, 0);
        STORE_TEXT(o->part, q, 1);
        STORE_TEXT(o->charset, q, 2);
        STORE_TEXT(o->encoding, q, 3);
        o->size = sqlite3_column_int64(q, 4);
    }
    store_done(db, q);
    store_run(db, "DELETE FROM links WHERE mail=?", "i", mail);
    for (int i = 0; i < count && why == MAIL_FINE; ++i) {
        const struct source *o = &sources[i];
        if (o->what == 1 && made.data && !poor(&made)) continue;
        struct piece piece = { .part = o->part };
        why = result(s, imap_do(&s->imap, piece_reply, &piece, "UID FETCH %" PRId64 " (BODY.PEEK[%s]<0.%d>)", uid, o->part, TEXT_MOST));
        if (why == MAIL_FINE && piece.there) {
            struct text clean = {0};
            size_t n = piece.bytes.size ? decode(piece.bytes.data, piece.bytes.size, o->encoding) : 0;
            mime_utf8(&clean, piece.bytes.data, n, o->charset);
            got = true;
            struct link_list links = { .store = db, .mail = mail };
            if (o->what == 2) invite = clean, clean = (struct text){0};
            else if (o->what == 0) mime_plain(&made, clean.data ? clean.data : "", clean.size, NULL, NULL);
            else {
                store_begin(db);
                mime_html(&page, clean.data ? clean.data : "", clean.size, keep_link, &links);
                store_commit(db, true);
            }
            text_free(&clean);
        }
        text_free(&piece.bytes);
    }
    if (why == MAIL_FINE || got) {
        const struct text *best = page.size > 0 ? &page : &made;
        store_begin(db);
        if (best == &made && made.size) {
            // Finds the addresses in what will be shown.
            struct link_list links = { .store = db, .mail = mail };
            struct text again = {0};
            mime_plain(&again, made.data, made.size, keep_link, &links);
            text_free(&again);
        }
        struct ics_invite i;
        if (invite.data && ics_invite(invite.data, s->address, &i))
            store_run(db, "INSERT OR REPLACE INTO invites(mail, uid, start, end, all_day, repeats, cancelled, reply, title, place, organiser, source)"
                          " VALUES(?,?,?,?,?,?,?,?,?,?,?,?)", "isiiiiiissss", mail, i.uid, i.event.start, i.event.end, (int64_t)i.event.all_day,
                      (int64_t)i.event.repeats, (int64_t)i.cancelled, (int64_t)i.reply, i.event.title, i.event.place, i.organiser, invite.data);
        store_run(db, "INSERT OR REPLACE INTO texts(mail, text) VALUES(?,?)", "is", mail, best->data ? best->data : "");
        store_run(db, "UPDATE mails SET text_is=? WHERE id=?", "ii", (int64_t)(got || !count ? MAIL_HERE : MAIL_GONE), mail);
        store_commit(db, true);
        why = MAIL_FINE;
    }
    if (why != MAIL_FINE) store_run(db, "UPDATE mails SET text_is=? WHERE id=?", "ii", (int64_t)MAIL_GONE, mail);
    text_free(&made);
    text_free(&page);
    text_free(&invite);
    return why;
}

// --- files ---

static void file_folder(char *out, size_t size, int64_t mail, int n)
{
    snprintf(out, size, MAIL_FOLDER "/files/%" PRId64 "-%d", mail, n);
}
void sync_remove_files(int64_t mail)
{
    for (int n = 0; n < FILES; ++n) {
        char folder[200], path[600];
        file_folder(folder, sizeof folder, mail, n);
        DIR *d = opendir(folder);
        if (!d) continue;
        for (struct dirent *e; (e = readdir(d));)
            if (*e->d_name != '.' && snprintf(path, sizeof path, "%s/%s", folder, e->d_name) < (int)sizeof path) unlink(path);
        closedir(d);
        rmdir(folder);
    }
}

// Base64 and the like in pieces. What belongs to the next piece waits in rest.
struct decoder { const char *encoding; char rest[8]; size_t left; };
static size_t decode_piece(struct decoder *d, char *bytes, size_t size, bool last)
{
    if (!strcmp(d->encoding, "base64")) {
        size_t n = 0;
        for (size_t i = 0; i < size; ++i) if (!strchr("\r\n \t", bytes[i])) bytes[n++] = bytes[i];
        size_t over = last ? 0 : n % 4;
        memcpy(d->rest, bytes + n - over, d->left = over);
        return mime_base64(bytes, n - over);
    }
    if (!strcmp(d->encoding, "quoted-printable")) {
        size_t over = 0;
        for (size_t k = 1; !last && k <= 3 && k <= size; ++k) if (bytes[size - k] == '=') over = k;
        memcpy(d->rest, bytes + size - over, d->left = over);
        return mime_quoted(bytes, size - over);
    }
    d->left = 0;
    return size;
}

enum mail_trouble sync_file(struct sync *s, int64_t mail, int file)
{
    struct store *db = s->store;
    sqlite3_stmt *q = store_ask(db, "SELECT m.uid, m.kept, f.part, f.encoding, f.name, f.state FROM files f JOIN mails m ON m.id=f.mail WHERE f.mail=? AND f.n=?",
                                "ii", mail, (int64_t)file);
    int64_t uid = 0;
    int kept = 0, state = MAIL_HERE;
    char part[24] = "", encoding[20] = "", name[96] = "", folder[120], path[MAIL_PATH], fresh[MAIL_PATH + 8];
    if (store_row(q)) {
        uid = sqlite3_column_int64(q, 0);
        kept = sqlite3_column_int(q, 1);
        STORE_TEXT(part, q, 2);
        STORE_TEXT(encoding, q, 3);
        STORE_TEXT(name, q, 4);
        state = sqlite3_column_int(q, 5);
    }
    store_done(db, q);
    if (!uid || state == MAIL_HERE) return MAIL_FINE;
    enum mail_trouble why = choose(s, (enum mail_folder)kept, NULL);
    // As sent, so that the percentage is right. The list has the size without its coat.
    int64_t size = store_number(db, 0, "SELECT size FROM files WHERE mail=? AND n=?", "ii", mail, (int64_t)file);
    if (!strcmp(encoding, "base64")) size = size * 78 / 57;
    if (why == MAIL_FINE && size > FILE_MOST) why = MAIL_FULL;
    file_folder(folder, sizeof folder, mail, file);
    mkdir(MAIL_FOLDER "/files", 0750);
    mkdir(folder, 0750);
    snprintf(path, sizeof path, "%s/%s", folder, name);
    snprintf(fresh, sizeof fresh, "%s/.part", folder);
    int fd = why == MAIL_FINE ? open(fresh, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0640) : -1;
    if (why == MAIL_FINE && fd < 0) why = MAIL_FULL;
    struct decoder decoder = { .encoding = encoding };
    int shown = 0;
    bool whole = false;
    for (int64_t at = 0; why == MAIL_FINE && !whole;) {
        struct piece piece = { .part = part };
        text_add(&piece.bytes, decoder.rest, decoder.left);
        size_t before = piece.bytes.size;
        why = result(s, imap_do(&s->imap, piece_reply, &piece, "UID FETCH %" PRId64 " (BODY.PEEK[%s]<%" PRId64 ".%d>)", uid, part, at, CHUNK));
        size_t got = piece.bytes.size - before;
        at += (int64_t)got;
        whole = got < CHUNK;
        if (why == MAIL_FINE && ((!piece.there && !at) || at > FILE_MOST)) why = MAIL_REFUSED;
        if (why == MAIL_FINE) {
            size_t n = piece.bytes.size ? decode_piece(&decoder, piece.bytes.data, piece.bytes.size, whole) : 0;
            for (size_t w = 0; w < n && why == MAIL_FINE;) {
                ssize_t wrote = write(fd, piece.bytes.data + w, n - w);
                if (wrote <= 0) why = MAIL_FULL;
                else w += (size_t)wrote;
            }
        }
        text_free(&piece.bytes);
        int percent = size ? (int)(at * 100 / size) : 0;
        if (percent > 99) percent = 99;
        if (why == MAIL_FINE && percent != shown && s->progress) s->progress(s->ctx, mail, file, shown = percent);
    }
    if (fd >= 0) close(fd);
    if (why == MAIL_FINE && rename(fresh, path)) why = MAIL_FULL;
    if (why != MAIL_FINE) unlink(fresh), rmdir(folder);
    struct stat is = {0};
    if (why == MAIL_FINE) stat(path, &is);
    store_run(db, "UPDATE files SET state=?1, percent=0, path=?2, used=?3, size=CASE WHEN ?4>0 THEN ?4 ELSE size END WHERE mail=?5 AND n=?6", "isiiii",
              (int64_t)(why == MAIL_FINE ? MAIL_HERE : MAIL_GONE), why == MAIL_FINE ? path : "", (int64_t)time(NULL), (int64_t)is.st_size, mail, (int64_t)file);
    return why;
}

// --- sending ---

// A file stays on the flash and is read from there, so a large one needs no memory of its own.
static bool load_file(const char *path, struct mime_file *out)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat is;
    bool good = fd >= 0 && !fstat(fd, &is) && S_ISREG(is.st_mode) && is.st_size <= SEND_MOST;
    out->data = "";
    out->size = 0;
    if (good && is.st_size) {
        void *data = mmap(NULL, (size_t)is.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        good = data != MAP_FAILED;
        if (good) out->data = data, out->size = (size_t)is.st_size;
    }
    if (fd >= 0) close(fd);
    return good;
}
static void unload(const struct mime_mail *m)
{
    for (int i = 0; i < m->file_count; ++i) if (m->files[i].size) munmap((void *)m->files[i].data, m->files[i].size);
}

static const char *type_of(const char *name)
{
    static const struct { const char *end, *type; } known[] = {
        { ".jpg", "image/jpeg" }, { ".jpeg", "image/jpeg" }, { ".png", "image/png" }, { ".gif", "image/gif" }, { ".webp", "image/webp" },
        { ".pdf", "application/pdf" }, { ".txt", "text/plain" }, { ".bmp", "image/bmp" }, { ".tif", "image/tiff" }, { ".tiff", "image/tiff" },
        { ".docx", "application/vnd.openxmlformats-officedocument.wordprocessingml.document" },
        { ".xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet" },
        { ".pptx", "application/vnd.openxmlformats-officedocument.presentationml.presentation" },
        { ".doc", "application/msword" }, { ".xls", "application/vnd.ms-excel" }, { ".ppt", "application/vnd.ms-powerpoint" },
        { ".odt", "application/vnd.oasis.opendocument.text" }, { ".ods", "application/vnd.oasis.opendocument.spreadsheet" },
        { ".odp", "application/vnd.oasis.opendocument.presentation" }, { ".rtf", "application/rtf" },
        { ".epub", "application/epub+zip" }, { ".zip", "application/zip" }, { ".csv", "text/csv" },
        { ".vcf", "text/vcard" }, { ".ics", "text/calendar" }
    };
    const char *dot = strrchr(name, '.');
    for (size_t i = 0; dot && i < sizeof known / sizeof *known; ++i) if (!strcasecmp(dot, known[i].end)) return known[i].type;
    return "application/octet-stream";
}

// The mail before, below what was written. It names no language, since the
// reader's may be another one.
static void quote(struct sync *s, struct text *out, int64_t mail, bool forward)
{
    struct mail m;
    char *old = malloc(MAIL_READ), day[40];
    if (!old || !store_mail(s->store, mail, &m)) return free(old);
    store_mail_text(s->store, mail, old, MAIL_READ);
    time_t when = (time_t)(m.when / 1000);
    struct tm t;
    localtime_r(&when, &t);
    strftime(day, sizeof day, "%Y-%m-%d %H:%M", &t);
    text_put(out, "\n\n");
    if (forward) text_format(out, "--- %s ---\n", m.subject);
    text_format(out, *m.name ? "%s <%s>, %s:\n" : "%s%s, %s:\n", m.name, m.address, day);
    if (forward) text_format(out, "\n%s\n", old);
    else for (const char *line = old; *line;) {
        size_t n = strcspn(line, "\n");
        text_format(out, "%s%.*s\n", *line == '>' ? ">" : "> ", (int)n, line);
        line += n + (line[n] == '\n');
    }
    free(old);
}

enum mail_trouble sync_send(struct sync *s, int64_t id)
{
    struct store *db = s->store;
    struct mail_draft *d = malloc(sizeof *d);
    if (!d || !store_draft(db, id, d)) return free(d), MAIL_FINE;
    store_run(db, "UPDATE drafts SET state=? WHERE id=?", "ii", (int64_t)MAIL_SENDING, id);
    if (s->changed) s->changed(s->ctx);
    char calendar[16384] = "", message[120] = "", parent[1000] = "", before[1000] = "";
    sqlite3_stmt *q = store_ask(db, "SELECT calendar, message FROM drafts WHERE id=?", "i", id);
    if (store_row(q)) STORE_TEXT(calendar, q, 0), STORE_TEXT(message, q, 1);
    store_done(db, q);
    if (!*message) {
        // The same mail keeps its name if it's sent once more, so nobody reads it twice.
        unsigned char random[12];
        sqlite3_randomness(sizeof random, random);
        char *c = message + sprintf(message, "<");
        for (size_t i = 0; i < sizeof random; ++i) c += sprintf(c, "%02x", random[i]);
        const char *at = strrchr(s->address, '@');
        snprintf(c, 64, "%.60s>", at ? at : "@localhost");
        store_run(db, "UPDATE drafts SET message=? WHERE id=?", "si", message, id);
    }
    q = store_ask(db, "SELECT message, parent FROM mails WHERE id=?", "i", d->about);
    if (d->how == MAIL_REPLY && store_row(q)) STORE_TEXT(parent, q, 0), STORE_TEXT(before, q, 1);
    store_done(db, q);

    enum mail_trouble why = MAIL_FINE;
    struct text text = {0};
    struct mime_mail m = { .from_name = s->name, .from = s->address, .to = d->to, .subject = d->subject, .id = message, .reply_to_id = parent,
                           .references = before, .when = (int64_t)time(NULL), .calendar = *calendar ? calendar : NULL, .method = "REPLY" };
    text_put(&text, d->text);
    if (d->about && !*calendar && d->how != MAIL_NEW) {
        sync_text(s, d->about);
        quote(s, &text, d->about, d->how == MAIL_FORWARD);
    }
    bool missing = false;
    if (*d->file) {
        // Its bytes are in a copy of our own, see change_attach().
        const char *name = strrchr(d->file, '/');
        char copy[200];
        name = name ? name + 1 : d->file;
        snprintf(copy, sizeof copy, MAIL_FOLDER "/drafts/%" PRId64, id);
        m.files[0] = (struct mime_file){ .name = name, .type = type_of(name) };
        bool ours = !strncmp(d->file, MAIL_FOLDER "/", sizeof MAIL_FOLDER); // Out of another mail
        missing = !load_file(ours ? d->file : copy, &m.files[m.file_count++]);
    }
    // All files of a mail that is passed on, or it isn't sent.
    struct mail_file files[MIME_FILES + 1];
    for (int i = 0; d->how == MAIL_FORWARD && !missing && store_file(db, d->about, i, &files[i]); ++i) {
        if ((missing = m.file_count == MIME_FILES)) break;
        if (files[i].is != MAIL_HERE) why = sync_file(s, d->about, i);
        if (why == MAIL_OFFLINE) break;
        m.files[m.file_count] = (struct mime_file){ .name = files[i].name, .type = files[i].type };
        missing = why != MAIL_FINE || !store_file(db, d->about, i, &files[i]) || !load_file(files[i].path, &m.files[m.file_count]);
        m.file_count += !missing;
    }
    m.text = text.data ? text.data : "";
    size_t whole = 0;
    for (int i = 0; i < m.file_count; ++i) whole += m.files[i].size;
    if (whole > SEND_MOST) missing = true;
    enum smtp_result did = SMTP_LATER;
    if (missing) did = SMTP_NEVER;
    else if (why == MAIL_FINE) {
        did = text.bad ? SMTP_LATER : smtp_send(s->smtp, s->user, s->secret, &m);
    }
    why = did == SMTP_SIGN_IN ? MAIL_SIGN_IN : did == SMTP_LATER ? MAIL_OFFLINE : MAIL_FINE;
    if (did == SMTP_SENT) {
        store_begin(db);
        char name[MAIL_NAME], address[MAIL_ADDRESS];
        for (int i = 0; mime_address(d->to, i, name, sizeof name, address, sizeof address); ++i) meet(db, name, address, (int64_t)time(NULL) * 1000, 3);
        store_run(db, "DELETE FROM drafts WHERE id=?", "i", id);
        store_commit(db, true);
        char copy[200];
        snprintf(copy, sizeof copy, MAIL_FOLDER "/drafts/%" PRId64, id);
        unlink(copy);
        char sent[300];
        // Google puts it there by itself.
        if (s->kind != MAIL_GOOGLE && sync_join(s) == MAIL_FINE && remote_folder(s, MAIL_SENT, sent, sizeof sent))
            result(s, imap_append(&s->imap, sent, &m));
    } else {
        // It isn't sent again by itself if it may have arrived.
        store_run(db, "UPDATE drafts SET state=? WHERE id=?", "ii", (int64_t)(did == SMTP_NEVER || did == SMTP_UNSURE ? MAIL_FAILED : MAIL_WAITING), id);
    }
    text_free(&text);
    unload(&m);
    free(d);
    return why;
}
