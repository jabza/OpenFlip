// The shell's side of talk.h. Chats and messages come from the records of
// the FlipChat service, which the shell only reads. The rest goes as words over
// a socket: what the owner does in one direction, what goes on in the other.
#define _GNU_SOURCE
#include "lang.h"
#include "phone/records.h"
#include "talk.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#ifndef TALK_FOLDER
#define TALK_FOLDER "/var/lib/openflip-talk"
#define TALK_SOCKET "/run/openflip-talk.sock"
#define TALK_LINKS "/run/openflip-talk-open"
#endif

enum {
    PACKET = 16384, EVENTS = 8, WRITERS = 8, NAMES = 64, ASKED = 32, WAITING = 32,
    RETRY = 2000, CALM = 200,                  // ms between tries, and between looks at the records
    SCREENS = 3, PIXELS = 240 * 320,
    LINKED = 100                               // A choice that only the service makes
};

static struct {
    int fd;
    bool shown, lit, wifi;                     // The tool is on the screen, and the screen is on
    bool awake;                                // The service needs the phone
    int64_t look_at;                           // By the wall clock, which goes on while the phone sleeps
    bool missing;                              // There's no service at all
    int64_t now, retry_at, looked_at;
    bool changed, stale, later;                // later: something changed, but not long after the last time
    char *waiting[WAITING];                    // Said while the service was away
    int waiting_count;

    sqlite3 *db;
    bool linked;
    struct talk_status status;
    struct talk_chat *chats;
    int chat_count, unread;
    int choices[TALK_CHOICES];
    struct { char jid[64], name[TALK_NAME]; } names[NAMES];

    int64_t open, typing_at, draft_chat;
    char *draft;
    struct { int64_t chat; char name[TALK_NAME]; } writers[WRITERS];
    struct talk_event events[EVENTS];
    int event_count;
    enum talk_search search;
    int64_t found;

    struct talk_audio audio;
    struct talk_view view;
    enum talk_picked picked;
    const uint16_t *screen;
    int shown_w, shown_h, shown_slot;
    int64_t asked[ASKED];
    int asked_next;
    unsigned small_turn;
} l = { .fd = -1, .status = { .loading = -1 }, .choices = { 1, 1, 1, 1 } };

static int64_t wall(void)
{
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static void copy(char *out, int size, const char *in) { records_copy(out, size, in); }

// --- words to the service ---

static bool pass(const char *words, int file)
{
    struct iovec part = { (void *)words, strlen(words) };
    union { char room[CMSG_SPACE(sizeof(int))]; struct cmsghdr align; } control = {0};
    struct msghdr m = { .msg_iov = &part, .msg_iovlen = 1 };
    if (file >= 0) {
        m.msg_control = control.room;
        m.msg_controllen = sizeof control.room;
        struct cmsghdr *c = CMSG_FIRSTHDR(&m);
        *c = (struct cmsghdr){ .cmsg_level = SOL_SOCKET, .cmsg_type = SCM_RIGHTS, .cmsg_len = CMSG_LEN(sizeof file) };
        memcpy(CMSG_DATA(c), &file, sizeof file);
    }
    return l.fd >= 0 && sendmsg(l.fd, &m, MSG_NOSIGNAL | MSG_DONTWAIT) >= 0;
}

__attribute__((format(printf, 1, 2))) static char *words(const char *form, ...)
{
    va_list list;
    char *out = NULL;
    va_start(list, form);
    if (vasprintf(&out, form, list) < 0) out = NULL;
    va_end(list);
    return out;
}

// What only counts now. It's lost if nobody listens.
#define TELL(...) do { char *w_ = words(__VA_ARGS__); if (w_) pass(w_, -1); free(w_); } while (0)

// What the owner decided. It waits until the service is back.
static void must(char *what)
{
    if (!what) return;
    if (!l.waiting_count && pass(what, -1)) { free(what); return; }
    if (l.waiting_count == WAITING) { free(what); return; }
    l.waiting[l.waiting_count++] = what;
}
#define MUST(...) must(words(__VA_ARGS__))

static void pass_waiting(void)
{
    int n = 0;
    while (n < l.waiting_count && pass(l.waiting[n], -1)) free(l.waiting[n++]);
    memmove(l.waiting, l.waiting + n, (size_t)(l.waiting_count -= n) * sizeof *l.waiting);
}

// --- the records ---

static sqlite3_stmt *ask(const char *sql, const char *types, ...)
{
    sqlite3_stmt *q = NULL;
    if (!l.db && sqlite3_open_v2(TALK_FOLDER "/chats.db", &l.db, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, NULL) != SQLITE_OK) {
        sqlite3_close(l.db);
        l.db = NULL;
        return NULL;
    }
    sqlite3_busy_timeout(l.db, 250);
    if (sqlite3_prepare_v2(l.db, sql, -1, &q, NULL) != SQLITE_OK) return NULL;
    va_list values;
    va_start(values, types);
    for (int i = 0; types[i]; ++i) {
        if (types[i] == 'i') sqlite3_bind_int64(q, i + 1, va_arg(values, int64_t));
        else sqlite3_bind_text(q, i + 1, va_arg(values, const char *), -1, SQLITE_TRANSIENT);
    }
    va_end(values);
    return q;
}
static bool row(sqlite3_stmt *q) { return q && sqlite3_step(q) == SQLITE_ROW; }
static const char *text(sqlite3_stmt *q, int i) { const char *t = (const char *)sqlite3_column_text(q, i); return t ? t : ""; }
static int64_t number(sqlite3_stmt *q, int i) { return sqlite3_column_int64(q, i); }
static int64_t single(sqlite3_stmt *q, int64_t otherwise)
{
    int64_t n = row(q) ? number(q, 0) : otherwise;
    sqlite3_finalize(q);
    return n;
}

// A person is who the owner's own contacts say, then who the other phone's do. What
// people call themselves has a sign before it, since anybody can be called Mum.
static void person_name(const char *number, const char *saved, const char *push, char out[TALK_NAME])
{
    if (*number && phone_name(number, out)) return;
    if (*saved) copy(out, TALK_NAME, saved);
    else if (*push) { char with[TALK_NAME + 8]; snprintf(with, sizeof with, "~%.*s", TALK_NAME, push); copy(out, TALK_NAME, with); }
    else if (*number) phone_spaced(number, false, out);
    else copy(out, TALK_NAME, T("Somebody"));
}

static void name_of(const char *jid, char out[TALK_NAME])
{
    if (!*jid) { copy(out, TALK_NAME, T("You")); return; }
    unsigned h = 0;
    for (const char *c = jid; *c; ++c) h = h*31 + (unsigned char)*c;
    h %= NAMES;
    if (strcmp(l.names[h].jid, jid)) {
        char found[TALK_NAME];
        sqlite3_stmt *q = ask("SELECT p.number, p.name, p.push FROM person p WHERE p.jid = coalesce((SELECT jid FROM alias WHERE lid = ?1), ?1)", "s", jid);
        if (row(q)) person_name(text(q, 0), text(q, 1), text(q, 2), found);
        else person_name("", "", "", found);
        sqlite3_finalize(q);
        if (strlen(jid) >= sizeof l.names[h].jid) { copy(out, TALK_NAME, found); return; }
        strcpy(l.names[h].jid, jid);
        strcpy(l.names[h].name, found);
    }
    copy(out, TALK_NAME, l.names[h].name);
}

// Is this the owner? News about a group only tells addresses.
static bool me(const char *jid)
{
    if (!*jid) return true;
    sqlite3_stmt *q = ask("SELECT coalesce((SELECT jid FROM alias WHERE lid = ?1), ?1)", "s", jid);
    bool mine = row(q) && *l.status.number && !strncmp(text(q, 0), l.status.number + 1, strlen(l.status.number + 1)) &&
                text(q, 0)[strlen(l.status.number + 1)] == '@';
    sqlite3_finalize(q);
    return mine;
}

static void person(const char *jid, bool inside, char out[TALK_NAME])
{
    if (me(jid)) copy(out, TALK_NAME, inside ? T("you") : T("You"));
    else name_of(jid, out);
}

// "added", and then a line for each of them, becomes a sentence.
static void tell_news(const char *who, const char *what, char *out, int size)
{
    char first[TALK_NAME], all[256] = "", code[16];
    const char *rest = strchr(what, '\n');
    snprintf(code, sizeof code, "%.*s", (int)(rest ? rest - what : (long)strlen(what)), what);
    rest = rest ? rest + 1 : "";
    bool mine = me(who);
    person(who, false, first);
    if (!strcmp(code, "named")) snprintf(out, (size_t)size, mine ? T("You changed the name to %s") : T("%s changed the name to %s"), mine ? rest : first, rest);
    else if (!strcmp(code, "about")) snprintf(out, (size_t)size, mine ? T("You changed the description") : T("%s changed the description"), first);
    else if (!strcmp(code, "made")) snprintf(out, (size_t)size, mine ? T("You made this group") : T("%s made this group"), first);
    else if (!strcmp(code, "closed")) copy(out, size, T("Only admins can write now"));
    else if (!strcmp(code, "opened")) copy(out, size, T("Everybody can write again"));
    else if (!strcmp(code, "vanish")) {
        int hours = atoi(rest) / 3600;
        if (!hours) copy(out, size, T("New messages stay"));
        else if (hours < 48) snprintf(out, (size_t)size, T("New messages disappear after %d hours"), hours);
        else snprintf(out, (size_t)size, T("New messages disappear after %d days"), hours / 24);
    } else {
        for (int n = 0; *rest; ++n) {
            char jid[64], name[TALK_NAME];
            int long_ = (int)strcspn(rest, "\n");
            snprintf(jid, sizeof jid, "%.*s", long_, rest);
            rest += long_ + (rest[long_] == '\n');
            if (n == 4) { strncat(all, " …", sizeof all - strlen(all) - 1); break; }
            person(jid, *who, name);
            snprintf(all + strlen(all), sizeof all - strlen(all), "%s%s", n ? ", " : "", name);
        }
        bool one = !strcmp(code, "joined") || !strcmp(code, "left"), came = !strcmp(code, "joined") || !strcmp(code, "added");
        if (one && mine) copy(out, size, came ? T("You joined") : T("You left"));
        else if (one) snprintf(out, (size_t)size, came ? T("%s joined") : T("%s left"), first);
        else if (!*who) snprintf(out, (size_t)size, came ? T("Added: %s") : T("Removed: %s"), all);
        else if (mine) snprintf(out, (size_t)size, came ? T("You added %s") : T("You removed %s"), all);
        else snprintf(out, (size_t)size, came ? T("%s added %s") : T("%s removed %s"), first, all);
    }
}

// Messages name people by their numbers, as in @447700900123.
static void name_people(char *in, int size)
{
    for (char *at = in; (at = strchr(at, '@')); ++at) {
        int digits = (int)strspn(at + 1, "0123456789");
        if (digits < 7 || digits > 20) continue;
        char jid[64], name[TALK_NAME];
        snprintf(jid, sizeof jid, "%.*s@lid", digits, at + 1);
        bool hidden = single(ask("SELECT 1 FROM alias WHERE lid = ?1 UNION SELECT 1 FROM person WHERE jid = ?1", "s", jid), 0);
        if (!hidden) snprintf(jid, sizeof jid, "%.*s@s.flipchat.net", digits, at + 1);
        if (!hidden && !me(jid) && !single(ask("SELECT 1 FROM person WHERE jid = ?", "s", jid), 0)) continue;
        if (me(jid)) copy(name, sizeof name, *l.status.name ? l.status.name : T("You"));
        else name_of(jid, name);
        int long_ = (int)strlen(name), rest = (int)strlen(at + 1 + digits);
        if (at + 1 + long_ + rest >= in + size) return;
        memmove(at + 1 + long_, at + 1 + digits, (size_t)rest + 1);
        memcpy(at + 1, name, (size_t)long_);
        at += long_;
    }
}

static void words_of(enum talk_type type, const char *sender, const char *said, const char *name, char *out, int size)
{
    if (type == TALK_NEWS) tell_news(sender, said, out, size);
    else {
        copy(out, size, type == TALK_FILE ? name : said);
        if (strchr(out, '@')) name_people(out, size);
    }
}

static bool muted(int64_t until) { return until < 0 || until > time(NULL); }

static void read_chats(void)
{
    static const char sql[] =
        "SELECT c.id, c.grp, c.name, c.archived, c.pinned, c.muted, c.unread, c.mentioned, c.closed AND NOT c.admin, c.draft, c.at,"
        " p.number, p.name, p.push, m.kind, m.state, m.sender, m.text, m.name, m.at"
        " FROM chat c LEFT JOIN person p ON p.jid = c.jid"
        " LEFT JOIN message m ON m.id = (SELECT id FROM message WHERE chat = c.id ORDER BY at DESC, id DESC LIMIT 1)"
        " WHERE m.id IS NOT NULL OR c.draft <> '' ORDER BY c.pinned DESC, max(c.at, coalesce(m.at, 0)) DESC, c.id DESC";
    static int room;
    sqlite3_stmt *q = ask(sql, "");
    int n = 0;
    l.unread = 0;
    while (row(q)) {
        if (n == room) {
            void *more = realloc(l.chats, (size_t)(room ? room*2 : 32) * sizeof *l.chats);
            if (!more) break;
            l.chats = more;
            room = room ? room*2 : 32;
        }
        struct talk_chat *c = &l.chats[n++];
        *c = (struct talk_chat){ .id = number(q, 0), .group = number(q, 1), .archived = number(q, 3), .pinned = number(q, 4), .muted = muted(number(q, 5)),
            .mentioned = number(q, 7), .closed = number(q, 8), .type = (enum talk_type)number(q, 14), .state = (enum talk_state)number(q, 15), .when = number(q, 19) * 1000 };
        int64_t unread = number(q, 6);
        c->unread = unread < 0 ? 1 : (int)unread; // One that the owner marked
        copy(c->number, TALK_NUMBER, text(q, 11));
        if (c->group) copy(c->name, TALK_NAME, *text(q, 2) ? text(q, 2) : T("Group"));
        else person_name(c->number, text(q, 12), text(q, 13), c->name);
        words_of(c->type, text(q, 16), text(q, 17), text(q, 18), c->last, TALK_START);
        if (c->group && c->state == TALK_RECEIVED && c->type != TALK_NEWS) name_of(text(q, 16), c->who);
        if (*text(q, 9)) {
            c->draft = true;
            copy(c->last, TALK_START, text(q, 9));
            if (!c->when) c->when = number(q, 10) * 1000;
        }
        l.unread += c->unread && !c->muted && !c->archived;
    }
    // Half a list, since the service was writing for so long. Once more then.
    if (!q || sqlite3_finalize(q) == SQLITE_OK) l.chat_count = n; else l.later = true;
    l.stale = false;
}

static void look(void)
{
    memset(l.names, 0, sizeof l.names);
    static const int standard[TALK_CHOICES] = { 1, 1, 1, 1 };
    memcpy(l.choices, standard, sizeof standard);
    l.linked = false;
    sqlite3_stmt *q = ask("SELECT name, value FROM choice", "");
    while (row(q)) {
        if (number(q, 0) == LINKED) l.linked = number(q, 1);
        else if (number(q, 0) >= 0 && number(q, 0) < TALK_CHOICES) l.choices[number(q, 0)] = (int)number(q, 1);
    }
    sqlite3_finalize(q);
    l.stale = l.changed = true;
    l.later = false;
    l.looked_at = l.now;
}

static const struct talk_chat *chats(void)
{
    if (l.stale) read_chats();
    return l.chats;
}

// --- the link ---

void talk_status(struct talk_status *out)
{
    *out = l.status;
    if (l.fd >= 0) return;
    out->link = l.missing ? TALK_ABSENT : l.linked ? TALK_LINKED : TALK_UNLINKED;
    out->online = TALK_OFFLINE;
}

static int country(void)
{
    struct phone_status s;
    phone_status(&s);
    return s.country > 0 ? s.country : 0;
}
void talk_link(const char *number)
{
    l.status.link = TALK_LINKING; // Until it says so itself
    l.status.trouble = TALK_FINE;
    *l.status.code = *l.status.typed = 0;
    MUST("link\n%s\n%d", number ? number : "", country());
}
void talk_link_stop(void) { MUST("nolink"); }
void talk_unlink(void) { MUST("unlink"); }

// --- chats ---

static bool listed(const struct talk_chat *c, bool archived, const char *filter)
{
    return filter && *filter ? phone_matches(filter, c->name, c->number) : c->archived == archived;
}
int talk_chat_count(bool archived, const char *filter)
{
    const struct talk_chat *c = chats();
    int n = 0;
    for (int i = 0; i < l.chat_count; ++i) n += listed(&c[i], archived, filter);
    return n;
}
static void with_writer(struct talk_chat *c)
{
    for (int i = 0; i < WRITERS; ++i) if (l.writers[i].chat == c->id) copy(c->typing, TALK_NAME, l.writers[i].name);
}
bool talk_chats(bool archived, const char *filter, int i, struct talk_chat *out)
{
    const struct talk_chat *c = chats();
    for (int k = 0; k < l.chat_count; ++k) {
        if (!listed(&c[k], archived, filter) || i--) continue;
        *out = c[k];
        with_writer(out);
        return true;
    }
    return false;
}
bool talk_chat(int64_t id, struct talk_chat *out)
{
    const struct talk_chat *c = chats();
    for (int i = 0; i < l.chat_count; ++i) if (c[i].id == id) { *out = c[i]; with_writer(out); return true; }
    // One without any message isn't in the list yet.
    sqlite3_stmt *q = ask("SELECT c.grp, c.name, p.number, p.name, p.push, c.archived, c.pinned, c.muted, c.closed AND NOT c.admin"
                          " FROM chat c LEFT JOIN person p ON p.jid = c.jid WHERE c.id = ?", "i", id);
    bool found = row(q);
    if (found) {
        *out = (struct talk_chat){ .id = id, .group = number(q, 0), .archived = number(q, 5), .pinned = number(q, 6), .muted = muted(number(q, 7)), .closed = number(q, 8) };
        copy(out->number, TALK_NUMBER, text(q, 2));
        if (out->group) copy(out->name, TALK_NAME, text(q, 1));
        else person_name(out->number, text(q, 3), text(q, 4), out->name);
    }
    sqlite3_finalize(q);
    return found;
}
int talk_unread(void) { chats(); return l.unread; }

void talk_open(int64_t chat)
{
    if (l.open == chat) return;
    l.open = chat;
    TELL("open\n%lld", (long long)chat);
}
void talk_typing(int64_t chat) { if (chat) TELL("typing\n%lld", (long long)chat); }

void talk_draft(int64_t chat, char out[TALK_TEXT])
{
    *out = 0;
    sqlite3_stmt *q = ask("SELECT draft FROM chat WHERE id = ?", "i", chat);
    if (row(q)) copy(out, TALK_TEXT, text(q, 0));
    sqlite3_finalize(q);
    if (!l.draft || l.draft_chat != chat) return;
    if (strcmp(out, l.draft)) copy(out, TALK_TEXT, l.draft); // Saved a moment ago
    else { free(l.draft); l.draft = NULL; }
}
void talk_draft_save(int64_t chat, const char *said)
{
    free(l.draft);
    l.draft = strdup(said);
    l.draft_chat = chat;
    MUST("draft\n%lld\n%s", (long long)chat, said);
}
void talk_mark(int64_t chat, enum talk_mark mark, bool on)
{
    static const char *const names[] = { [TALK_ARCHIVE] = "archive", [TALK_PIN] = "pin", [TALK_MUTE] = "mute", [TALK_UNREAD] = "unread", [TALK_BLOCK] = "block" };
    MUST("mark\n%lld\n%s\n%d", (long long)chat, names[mark], on);
}
void talk_clear(int64_t chat) { MUST("clear\n%lld", (long long)chat); }
void talk_leave(int64_t chat) { MUST("leave\n%lld", (long long)chat); }
void talk_vanish(int64_t chat, int seconds) { MUST("vanish\n%lld\n%d", (long long)chat, seconds); }

void talk_find(const char *number)
{
    l.search = TALK_ASKING;
    char *w = words("find\n%s\n%d", number, country());
    if (!w || !pass(w, -1)) l.search = TALK_NO_ANSWER;
    free(w);
}
enum talk_search talk_found(int64_t *chat)
{
    enum talk_search was = l.search;
    *chat = l.found;
    if (was != TALK_ASKING) l.search = TALK_IDLE;
    return was;
}

bool talk_info(int64_t chat, struct talk_info *out)
{
    static int64_t asked;
    *out = (struct talk_info){0};
    sqlite3_stmt *q = ask("SELECT about, vanish, blocked, admin, (SELECT count(*) FROM member WHERE chat = chat.id) FROM chat WHERE id = ?", "i", chat);
    bool found = row(q);
    if (found) {
        copy(out->about, sizeof out->about, text(q, 0));
        out->vanish = (int)number(q, 1);
        out->blocked = number(q, 2);
        out->admin = number(q, 3);
        out->members = (int)number(q, 4);
    }
    sqlite3_finalize(q);
    // It may have changed since the last time.
    if (found && asked != chat) TELL("info\n%lld", (long long)chat);
    asked = chat;
    return found;
}
bool talk_members(int64_t chat, int i, struct talk_member *out)
{
    *out = (struct talk_member){0};
    sqlite3_stmt *q = ask("SELECT m.jid, m.admin, p.number, p.name, p.push FROM member m LEFT JOIN person p ON p.jid = m.jid WHERE m.chat = ?"
                          " ORDER BY m.jid = '', m.admin DESC, p.name = '', p.name, p.push LIMIT 1 OFFSET ?", "ii", chat, (int64_t)i);
    bool found = row(q);
    if (found) {
        out->me = !*text(q, 0);
        out->admin = number(q, 1);
        copy(out->number, TALK_NUMBER, text(q, 2));
        if (!out->me) person_name(out->number, text(q, 3), text(q, 4), out->name);
    }
    sqlite3_finalize(q);
    return found;
}

// --- messages ---

#define MESSAGE "SELECT m.id, m.at, m.kind, m.state, m.starred, m.edited, m.forwarded, m.heard, m.sender, m.text, m.name, m.seconds, m.bytes, m.file," \
                " m.width, m.height, m.quote_sender, m.quote_kind, m.quote_text, m.chat FROM message m "
static void give(sqlite3_stmt *q, struct talk_message *m)
{
    *m = (struct talk_message){ .id = number(q, 0), .when = number(q, 1) * 1000, .type = (enum talk_type)number(q, 2), .state = (enum talk_state)number(q, 3),
        .starred = number(q, 4), .edited = number(q, 5), .forwarded = number(q, 6), .heard = number(q, 7), .seconds = (int)number(q, 11), .bytes = number(q, 12),
        .file = (enum talk_file)number(q, 13), .width = (int)number(q, 14), .height = (int)number(q, 15) };
    if (*text(q, 8)) name_of(text(q, 8), m->from);
    words_of(m->type, text(q, 8), text(q, 9), text(q, 10), m->text, TALK_TEXT);
    if (sqlite3_column_type(q, 16) != SQLITE_NULL) {
        name_of(text(q, 16), m->quote_from);
        m->quote_type = (enum talk_type)number(q, 17);
        words_of(m->quote_type, text(q, 16), text(q, 18), text(q, 18), m->quote, TALK_START);
    }
    sqlite3_stmt *r = ask("SELECT emoji, count(*) FROM reaction WHERE message = ? GROUP BY emoji ORDER BY count(*) DESC, min(at)", "i", m->id);
    while (row(r)) {
        m->reacted += (int)number(r, 1);
        if (strlen(m->reactions) + strlen(text(r, 0)) < TALK_EMOJI) strcat(m->reactions, text(r, 0));
    }
    sqlite3_finalize(r);
}
int talk_message_count(int64_t chat) { return (int)single(ask("SELECT count(*) FROM message WHERE chat = ?", "i", chat), 0); }
bool talk_message(int64_t chat, int back, struct talk_message *out)
{
    sqlite3_stmt *q = ask(MESSAGE "WHERE m.chat = ? ORDER BY m.at DESC, m.id DESC LIMIT 1 OFFSET ?", "ii", chat, (int64_t)back);
    bool found = row(q);
    if (found) give(q, out);
    sqlite3_finalize(q);
    return found;
}
int talk_message_back(int64_t chat, int64_t id)
{
    return (int)single(ask("SELECT (SELECT count(*) FROM message n WHERE n.chat = m.chat AND (n.at, n.id) > (m.at, m.id)) FROM message m"
                           " WHERE m.chat = ? AND m.id = ?", "ii", chat, id), -1);
}
int talk_starred_count(void) { return (int)single(ask("SELECT count(*) FROM message WHERE starred", ""), 0); }
bool talk_starred(int i, int64_t *chat, struct talk_message *out)
{
    sqlite3_stmt *q = ask(MESSAGE "WHERE m.starred ORDER BY m.at DESC, m.id DESC LIMIT 1 OFFSET ?", "i", (int64_t)i);
    bool found = row(q);
    if (found) { *chat = number(q, 19); give(q, out); }
    sqlite3_finalize(q);
    return found;
}

void talk_send(int64_t chat, const char *said, int64_t answers) { MUST("send\n%lld\n%lld\n%s", (long long)chat, (long long)answers, said); }
void talk_send_place(int64_t chat, double latitude, double longitude) { MUST("place\n%lld\n%.6f\n%.6f", (long long)chat, latitude, longitude); }
void talk_send_person(int64_t chat, const char *name, const char *number) { MUST("person\n%lld\n%s\n%s", (long long)chat, number, name); }
void talk_retry(int64_t message) { MUST("retry\n%lld", (long long)message); }
void talk_edit(int64_t message, const char *said) { MUST("edit\n%lld\n%s", (long long)message, said); }
void talk_delete(int64_t message, bool everyone) { MUST("delete\n%lld\n%d", (long long)message, everyone); }
void talk_react(int64_t message, const char *emoji) { MUST("react\n%lld\n%s", (long long)message, emoji); }
void talk_star(int64_t message, bool on) { MUST("star\n%lld\n%d", (long long)message, on); }
void talk_forward(int64_t message, int64_t chat) { MUST("forward\n%lld\n%lld", (long long)message, (long long)chat); }

bool talk_poll(int64_t message, struct talk_poll *out)
{
    *out = (struct talk_poll){ .many = single(ask("SELECT many FROM message WHERE id = ?", "i", message), 0) };
    sqlite3_stmt *q = ask("SELECT a.text, count(v.who), coalesce(max(v.who = ''), 0) FROM answer a LEFT JOIN vote v ON v.message = a.message AND v.options >> a.n & 1"
                          " WHERE a.message = ? GROUP BY a.n ORDER BY a.n LIMIT 12", "i", message);
    for (; row(q) && out->count < 12; ++out->count) {
        copy(out->option[out->count].text, TALK_NAME, text(q, 0));
        out->option[out->count].votes = (int)number(q, 1);
        out->option[out->count].mine = number(q, 2);
    }
    sqlite3_finalize(q);
    return out->count;
}
void talk_vote(int64_t message, unsigned options) { MUST("vote\n%lld\n%u", (long long)message, options); }
bool talk_place(int64_t message, double *latitude, double *longitude)
{
    sqlite3_stmt *q = ask("SELECT latitude, longitude FROM message WHERE id = ? AND latitude IS NOT NULL", "i", message);
    bool found = row(q);
    if (found) { *latitude = sqlite3_column_double(q, 0); *longitude = sqlite3_column_double(q, 1); }
    sqlite3_finalize(q);
    return found;
}
bool talk_person(int64_t message, char name[TALK_NAME], char number_[TALK_NUMBER])
{
    sqlite3_stmt *q = ask("SELECT text, name FROM message WHERE id = ? AND kind = 8", "i", message);
    bool found = row(q);
    if (found) { copy(name, TALK_NAME, text(q, 0)); copy(number_, TALK_NUMBER, text(q, 1)); }
    sqlite3_finalize(q);
    return found && *number_;
}

// --- pictures and sounds ---

bool talk_small(int64_t message, uint16_t *rgb565, int room)
{
    char path[96];
    snprintf(path, sizeof path, TALK_FOLDER "/small/%lld", (long long)message);
    int64_t size = 2 * single(ask("SELECT width * height FROM message WHERE id = ?", "i", message), 0);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    bool read_all = fd >= 0 && size > 0 && size <= room * 2LL && read(fd, rgb565, (size_t)size) == size && !read(fd, &(char){0}, 1);
    if (fd >= 0) close(fd);
    if (read_all) return true;
    for (int i = 0; i < ASKED; ++i) if (l.asked[i] == message) return false;
    l.asked[l.asked_next++ % ASKED] = message;
    TELL("small\n%lld", (long long)message);
    return false;
}
// The file stays open, so it can't go while another Tool reads it. The link gives it
// back its name, since that says what it is.
bool talk_file(int64_t message, char path[TALK_PATH])
{
    static char last[TALK_PATH];
    static int file = -1;
    struct talk_message m = {0};
    char own[96], at[32], name[100];
    sqlite3_stmt *q = ask(MESSAGE "WHERE m.id = ?", "i", message);
    bool found = row(q);
    if (found) give(q, &m);
    sqlite3_finalize(q);
    if (!found || m.file != TALK_HERE) return false;
    snprintf(own, sizeof own, TALK_FOLDER "/files/%lld", (long long)message);
    int fd = open(own, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return false;
    if (file >= 0) close(file);
    if (*last) unlink(last);
    file = fd;
    if (m.type == TALK_FILE) copy(name, sizeof name, m.text + strspn(m.text, "."));
    else snprintf(name, sizeof name, "FlipChat %lld.%s", (long long)message, m.type == TALK_STICKER ? "webp" : "jpg");
    for (char *c = name; *c; ++c) if (*c == '/' || (unsigned char)*c < ' ') *c = '_';
    snprintf(path, TALK_PATH, TALK_LINKS "/%s", *name ? name : "FlipChat");
    snprintf(at, sizeof at, "/proc/self/fd/%d", file);
    snprintf(last, sizeof last, "%s", path);
    mkdir(TALK_LINKS, 0700);
    unlink(path);
    return !symlink(at, path);
}
unsigned talk_small_turn(void) { return l.small_turn; }
void talk_fetch(int64_t message) { MUST("fetch\n%lld", (long long)message); }

static void show(void)
{
    const struct talk_view *v = &l.view;
    TELL("show\n%lld\n%d\n%d\n%d\n%d\n%d\n%d", (long long)v->message, v->width, v->height, v->zoom, v->x, v->y, v->turned);
}
void talk_show(const struct talk_view *view)
{
    if (view->message != l.view.message) l.shown_w = 0;
    l.view = *view;
    show();
}
const uint16_t *talk_shown(int *width, int *height)
{
    *width = l.shown_w;
    *height = l.shown_h;
    return l.screen && l.shown_w ? l.screen + l.shown_slot * PIXELS : NULL;
}

bool talk_pick(const char *path)
{
    int file = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    bool gone = file >= 0 && pass("pick", file);
    if (file >= 0) close(file);
    l.picked = gone ? TALK_PICKING : TALK_NO_PHOTO;
    return gone;
}
enum talk_picked talk_picked(void) { return l.picked; }
void talk_send_photo(int64_t chat, const char *caption) { MUST("photo\n%lld\n%s", (long long)chat, caption); l.picked = TALK_NOT_PICKED; }

void talk_audio(struct talk_audio *out) { *out = l.audio; }
void talk_play(int64_t message) { TELL("play\n%lld", (long long)message); }
void talk_play_from(int ms) { l.audio.ms = ms; TELL("seek\n%d", ms); }
void talk_play_stop(void) { TELL("play-stop"); }
void talk_record(void) { l.audio = (struct talk_audio){ .recording = true }; TELL("record"); }
void talk_record_stop(void) { TELL("record-stop"); }
void talk_record_drop(void) { TELL("record-drop"); }
void talk_record_send(int64_t chat) { MUST("voice\n%lld", (long long)chat); }

int talk_choice(enum talk_choice choice) { return l.choices[choice]; }
void talk_choose(enum talk_choice choice, int value) { l.choices[choice] = value; MUST("choose\n%d\n%d", choice, value); }
void talk_tidy(void) { MUST("tidy"); }

bool talk_event(struct talk_event *out)
{
    if (!l.event_count) return false;
    *out = l.events[0];
    memmove(l.events, l.events + 1, (size_t)--l.event_count * sizeof *l.events);
    return true;
}

// --- words from the service ---

static const char *line(const char *w, int i)
{
    for (; i && w; --i) if ((w = strchr(w, '\n'))) ++w;
    return w ? w : "";
}
static int64_t num(const char *w, int i) { return strtoll(line(w, i), NULL, 10); }
static void part(char *out, int size, const char *w, int i)
{
    const char *from = line(w, i);
    char cut[512];
    snprintf(cut, sizeof cut, "%.*s", (int)strcspn(from, "\n"), from);
    copy(out, size, cut);
}

static void on_event(const char *w)
{
    int kind = (int)num(w, 0);
    if (kind > 4) return;
    if (l.event_count == EVENTS) memmove(l.events, l.events + 1, (size_t)--l.event_count * sizeof *l.events);
    struct talk_event *e = &l.events[l.event_count++];
    *e = (struct talk_event){ .kind = kind, .chat = num(w, 1) };
    struct talk_chat c;
    struct talk_message m;
    l.stale = true;
    if (talk_chat(e->chat, &c)) copy(e->name, TALK_NAME, c.name);
    sqlite3_stmt *q = ask(MESSAGE "WHERE m.id = ?", "i", num(w, 2));
    if (row(q)) {
        give(q, &m);
        e->type = m.type;
        copy(e->text, TALK_START, m.text);
        if (c.group) copy(e->who, TALK_NAME, m.from);
    }
    sqlite3_finalize(q);
}

// The service can't make this memory smaller, or the shell would fall over it.
static void take_screen(int fd)
{
    enum { ALL = SCREENS * PIXELS * 2 };
    struct stat s;
    int seals = fcntl(fd, F_GET_SEALS);
    if (fstat(fd, &s) || s.st_size != ALL || seals < 0 || !(seals & F_SEAL_SHRINK)) return;
    void *map = mmap(NULL, ALL, PROT_READ, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED) return;
    if (l.screen) munmap((void *)l.screen, ALL);
    l.screen = map;
}

static void hear(const char *w, int file)
{
    const char *rest = line(w, 1);
    size_t n = strcspn(w, "\n");
#define IS(word) (n == sizeof word - 1 && !memcmp(w, word, n))
    if (IS("changed")) l.later = true;
    else if (IS("status")) {
        struct talk_status *s = &l.status;
        s->link = (enum talk_link)(num(rest, 0) & 3);
        s->online = (enum talk_online)(num(rest, 1) % 3);
        s->trouble = (enum talk_trouble)(num(rest, 2) % (TALK_NO_ROOM + 1));
        s->loading = (int)num(rest, 3);
        s->size = num(rest, 4);
        part(s->code, sizeof s->code, rest, 5);
        part(s->typed, sizeof s->typed, rest, 6);
        part(s->number, sizeof s->number, rest, 7);
        part(s->name, sizeof s->name, rest, 8);
        l.changed = true;
    } else if (IS("typing")) {
        int64_t chat = num(rest, 0);
        char who[64];
        part(who, sizeof who, rest, 1);
        int at = 0;
        for (int i = 0; i < WRITERS; ++i) if (l.writers[i].chat == chat) { at = i; break; } else if (!l.writers[i].chat) at = i;
        l.writers[at].chat = *who ? chat : 0;
        if (*who) name_of(who, l.writers[at].name);
        l.changed = true;
    } else if (IS("found")) {
        l.search = (enum talk_search)(num(rest, 0) % (TALK_NO_ANSWER + 1));
        l.found = num(rest, 1);
        l.changed = true;
    } else if (IS("event")) { on_event(rest); l.changed = true; }
    else if (IS("audio")) {
        l.audio = (struct talk_audio){ .message = num(rest, 0), .paused = num(rest, 1), .recording = num(rest, 2), .recorded = num(rest, 3),
                                     .ms = (int)num(rest, 4), .length = (int)num(rest, 5), .level = (int)num(rest, 6) };
        l.changed = true;
    } else if (IS("small")) {
        for (int i = 0; i < ASKED; ++i) if (l.asked[i] == num(rest, 0)) l.asked[i] = 0;
        ++l.small_turn;
        l.changed = true;
    } else if (IS("screen") && file >= 0) take_screen(file);
    else if (IS("shown")) {
        int64_t width = num(rest, 0), height = num(rest, 1), slot = num(rest, 2);
        if (width > 0 && height > 0 && width <= 320 && height <= 320 && width*height <= PIXELS && slot >= 0 && slot < SCREENS) {
            l.shown_w = (int)width;
            l.shown_h = (int)height;
            l.shown_slot = (int)slot;
        }
        l.changed = true;
    } else if (IS("awake")) {
        l.awake = num(rest, 0);
        l.look_at = num(rest, 1) > 0 ? wall() + num(rest, 1)*1000 : 0;
    } else if (IS("picked")) { l.picked = num(rest, 0) ? TALK_PICKED : TALK_NO_PHOTO; l.changed = true; }
#undef IS
}

static void hang_up(void)
{
    if (l.fd >= 0) close(l.fd);
    l.fd = -1;
    l.retry_at = l.now + RETRY;
    l.awake = false;
    l.look_at = 0;
    l.audio = (struct talk_audio){0};
    l.status.online = TALK_OFFLINE;
    if (l.status.link == TALK_LINKING) l.status.link = TALK_UNLINKED;
    if (l.search == TALK_ASKING) l.search = TALK_NO_ANSWER;
    memset(l.writers, 0, sizeof l.writers);
    memset(l.asked, 0, sizeof l.asked);
    l.shown_w = 0;
    l.changed = true;
}

static void front(void) { TELL("visible\n%d\n%d\n%d", l.shown, l.wifi, l.lit); }

static void call(void)
{
    struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = TALK_SOCKET };
    l.fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    bool there = l.fd >= 0 && !connect(l.fd, (struct sockaddr *)&a, sizeof a);
    if (there == l.missing) l.changed = true;
    l.missing = !there;
    if (!there) { hang_up(); return; }
    if (!l.status.link) l.status.link = l.linked ? TALK_LINKED : TALK_UNLINKED; // It will say more
    front();
    if (l.open) TELL("open\n%lld", (long long)l.open);
    if (l.view.message > 0) show();
}

static void listen_to_it(void)
{
    char said[PACKET + 1];
    while (l.fd >= 0) {
        struct iovec to = { said, PACKET };
        union { char room[CMSG_SPACE(sizeof(int))]; struct cmsghdr align; } control;
        struct msghdr m = { .msg_iov = &to, .msg_iovlen = 1, .msg_control = control.room, .msg_controllen = sizeof control.room };
        ssize_t n = recvmsg(l.fd, &m, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && errno == EAGAIN) return;
        if (n <= 0) { hang_up(); return; }
        int file = -1;
        struct cmsghdr *c = CMSG_FIRSTHDR(&m);
        if (c && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) memcpy(&file, CMSG_DATA(c), sizeof file);
        said[n] = 0;
        if (!(m.msg_flags & MSG_TRUNC)) hear(said, file);
        if (file >= 0) close(file);
    }
}

// --- for the shell's loop ---

// The service only runs while the phone is linked or while somebody looks at the
// tool. So it's called then, and left alone otherwise.
static bool wanted(void) { return l.linked || l.shown || l.waiting_count || (l.fd >= 0 && l.status.link == TALK_LINKED); }

void talk_front(bool shown, bool lit, bool wifi)
{
    if (l.shown == shown && l.lit == lit && l.wifi == wifi) return;
    l.shown = shown;
    l.lit = lit;
    l.wifi = wifi;
    front();
}

bool talk_awake(int64_t *look_at)
{
    *look_at = l.look_at;
    return l.awake;
}

void talk_start(void) { look(); }
void talk_close(void)
{
    hang_up();
    sqlite3_close_v2(l.db);
    l.db = NULL;
}

bool talk_update(int64_t now)
{
    l.now = now;
    if (l.fd < 0 && wanted() && now >= l.retry_at) call();
    listen_to_it();
    if (l.fd >= 0 && !wanted() && l.status.link == TALK_UNLINKED) { hang_up(); l.retry_at = 0; }
    if (l.fd >= 0) pass_waiting();
    if (l.look_at && wall() >= l.look_at) {
        l.look_at = 0;
        l.awake = l.fd >= 0;                   // Until the service says how long it takes
        TELL("look");
    }
    // Hundreds of chats arrive one after the other when the phone was just linked.
    if (l.later && now - l.looked_at >= CALM) look();
    bool changed = l.changed;
    l.changed = false;
    return changed;
}
int talk_wait(struct pollfd *peer, int timeout, int64_t now)
{
    *peer = (struct pollfd){ .fd = l.fd, .events = POLLIN };
    int64_t due = l.fd < 0 && wanted() ? l.retry_at : l.later ? l.looked_at + CALM : l.waiting_count ? now + CALM : INT64_MAX;
    if (l.look_at && l.look_at - wall() < due - now) due = now + l.look_at - wall();
    if (due == INT64_MAX) return timeout;
    int64_t left = due > now ? due - now : 0;
    return timeout < 0 || left < timeout ? (int)left : timeout;
}
