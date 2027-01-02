// The shell's side of the service for Signal and Telegram. Chats and messages come from
// the service's records, which the shell only reads. The rest goes as words over a
// socket: what the owner does in one direction, what goes on in the other.
#define _GNU_SOURCE
#include "lang.h"
#include "phone/records.h"
#include "net.h"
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
    PACKET = 16384, EVENTS = 8, WRITERS = 8, NAMES = 64, ASKED = 32, WAITING = 32, GIFS = 24,
    RETRY = 2000, CALM = 200,                  // ms between tries, and between looks at the records
    PATIENCE = 10000,                          // ms until older messages are asked for again
    PAGE = 12,                                 // So many before the oldest one is on the screen
    SCREENS = 3, PIXELS = 240 * 320,
    KEY = 64,                                  // What the service calls a person. Empty is the owner
    SIGNED_IN = 100                            // Choices that only the service makes, one for each network
};

// Pictures in memory that the service shares, for one that moves: the newest of them is
// shown while the service draws the next.
struct screen { const uint16_t *pixels; int width, height, slot; };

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
    bool in[TALK_NETS];
    struct talk_account account[TALK_NETS];
    int64_t account_at[TALK_NETS];
    bool full;
    int64_t size;
    struct talk_chat *chats;
    int chat_count, unread;
    int choices[TALK_CHOICES];
    struct { char key[KEY], name[TALK_NAME]; } names[NAMES];

    int64_t open, typing_at, draft_chat;
    char *draft;
    struct { int64_t chat; int count; } counted; // Since the last look
    struct { int64_t chat; int count; int64_t at; } older;
    struct { int64_t chat; char name[TALK_NAME]; } writers[WRITERS];
    struct talk_event events[EVENTS];
    int event_count;
    enum talk_search search;
    int64_t found[TALK_NETS];

    struct talk_audio audio;
    struct talk_view view;
    enum talk_picked picked;
    bool film;
    struct talk_camera camera;
    int64_t film_at;
    struct screen screen, theirs, own;
    int64_t asked[ASKED];
    int asked_next;
    unsigned small_turn;

    enum talk_search gifs;
    int gif_count;
    struct { const uint16_t *pixels; int pictures, each; bool asked; } gif[GIFS];
    struct talk_call call;
} l = { .fd = -1, .choices = { 0, 1, 1, 1 } };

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

// A person is who the owner's contacts say, and otherwise who they say they are.
static void person_name(const char *number, const char *own, char out[TALK_NAME])
{
    if (*number && phone_name(number, out)) return;
    if (!strcmp(own, "Saved messages")) copy(out, TALK_NAME, T("Saved messages")); // The chat with oneself
    else if (*own) copy(out, TALK_NAME, own);
    else if (*number) phone_spaced(number, false, out);
    else copy(out, TALK_NAME, T("Somebody"));
}

// In a channel it's the channel that writes.
static void name_of(const char *key, char out[TALK_NAME])
{
    if (!*key || !strcmp(key, "me")) { copy(out, TALK_NAME, T("You")); return; }
    unsigned h = 0;
    for (const char *c = key; *c; ++c) h = h*31 + (unsigned char)*c;
    h %= NAMES;
    if (strcmp(l.names[h].key, key)) {
        char found[TALK_NAME];
        sqlite3_stmt *q = ask("SELECT p.number, p.name FROM person p WHERE p.key = coalesce((SELECT key FROM alias WHERE other = ?1), ?1)"
                              " UNION ALL SELECT '', name FROM chat WHERE key = ?1 AND grp", "s", key);
        if (row(q)) person_name(text(q, 0), text(q, 1), found);
        else person_name("", "", found);
        sqlite3_finalize(q);
        if (strlen(key) >= sizeof l.names[h].key) { copy(out, TALK_NAME, found); return; }
        strcpy(l.names[h].key, key);
        strcpy(l.names[h].name, found);
    }
    copy(out, TALK_NAME, l.names[h].name);
}

// "added", and then a line for each of them, becomes a sentence.
static void tell_news(const char *who, const char *what, char *out, int size)
{
    char first[TALK_NAME], all[256] = "", code[16];
    const char *rest = strchr(what, '\n');
    snprintf(code, sizeof code, "%.*s", (int)(rest ? rest - what : (long)strlen(what)), what);
    rest = rest ? rest + 1 : "";
    bool mine = !*who;
    name_of(who, first);
#define IS(word) (!strcmp(code, word))
    if (IS("named")) snprintf(out, (size_t)size, mine ? T("You changed the name to %s") : T("%s changed the name to %s"), mine ? rest : first, rest);
    else if (IS("about")) snprintf(out, (size_t)size, mine ? T("You changed the description") : T("%s changed the description"), first);
    else if (IS("photo")) snprintf(out, (size_t)size, mine ? T("You changed the picture") : T("%s changed the picture"), first);
    else if (IS("pinned")) snprintf(out, (size_t)size, mine ? T("You pinned a message") : T("%s pinned a message"), first);
    else if (IS("made")) snprintf(out, (size_t)size, mine ? T("You made this group") : T("%s made this group"), first);
    else if (IS("closed")) copy(out, size, T("Only admins can write now"));
    else if (IS("opened")) copy(out, size, T("Everybody can write again"));
    else if (IS("safety")) snprintf(out, (size_t)size, T("%s has a new safety number, maybe from a new phone"), first);
    else if (IS("says")) copy(out, size, rest);
    else if (IS("vanish")) {
        int seconds = atoi(rest), hours = seconds / 3600;
        if (seconds <= 0) copy(out, size, T("New messages stay"));
        else if (seconds < 120) copy(out, size, T("New messages disappear after a minute"));
        else if (hours < 1) snprintf(out, (size_t)size, T("New messages disappear after %d minutes"), seconds / 60);
        else if (hours == 1) copy(out, size, T("New messages disappear after an hour"));
        else if (hours < 48) snprintf(out, (size_t)size, T("New messages disappear after %d hours"), hours);
        else snprintf(out, (size_t)size, T("New messages disappear after %d days"), hours / 24);
    } else if (IS("joined") || IS("left") || IS("added") || IS("removed")) {
        bool came = IS("joined") || IS("added"), by_itself = IS("joined") || IS("left"), me = false;
        int n = 0;
        for (; *rest; ++n) {
            char key[KEY], name[TALK_NAME];
            int long_ = (int)strcspn(rest, "\n");
            snprintf(key, sizeof key, "%.*s", long_, rest);
            rest += long_ + (rest[long_] == '\n');
            if (n == 4) { strncat(all, " …", sizeof all - strlen(all) - 1); break; }
            me = !strcmp(key, "me");
            if (me && !by_itself) copy(name, sizeof name, T("you")); else name_of(key, name);
            snprintf(all + strlen(all), sizeof all - strlen(all), "%s%s", n ? ", " : "", name);
        }
        if (by_itself && me && n == 1) copy(out, size, came ? T("You joined") : T("You left"));
        else if (by_itself) snprintf(out, (size_t)size, came ? T("%s joined") : T("%s left"), n ? all : first);
        else if (mine) snprintf(out, (size_t)size, came ? T("You added %s") : T("You removed %s"), all);
        else snprintf(out, (size_t)size, came ? T("%s added %s") : T("%s removed %s"), first, all);
    } else copy(out, size, T("Something that this phone can't show"));
#undef IS
}

static void words_of(enum talk_type type, const char *sender, const char *said, const char *name, char *out, int size)
{
    if (type == TALK_NEWS) tell_news(sender, said, out, size);
    else copy(out, size, type == TALK_FILE ? name : said);
}

static bool muted(int64_t until) { return until < 0 || until > time(NULL); }

#define CHAT "SELECT c.id, c.net, c.grp, c.name, c.archived, c.pinned, c.muted, c.unread, c.mentioned, c.closed, c.callable, c.draft, c.at, p.number, p.name," \
             " m.kind, m.state, m.sender, m.text, m.name, m.at, m.seconds, m.video" \
             " FROM chat c LEFT JOIN person p ON p.key = c.key LEFT JOIN message m ON m.id =" \
             " (SELECT id FROM message WHERE chat = c.id AND rank >= c.window ORDER BY rank DESC, id DESC LIMIT 1) "
static void give_chat(sqlite3_stmt *q, struct talk_chat *c)
{
    *c = (struct talk_chat){ .id = number(q, 0), .net = (enum talk_net)(number(q, 1) % TALK_NETS), .group = number(q, 2), .archived = number(q, 4), .pinned = number(q, 5),
        .muted = muted(number(q, 6)), .mentioned = number(q, 8), .closed = number(q, 9), .callable = number(q, 10), .type = (enum talk_type)number(q, 15),
        .state = (enum talk_state)number(q, 16), .when = number(q, 20) * 1000, .seconds = (int)number(q, 21), .video = number(q, 22) };
    int64_t unread = number(q, 7);
    c->unread = unread < 0 ? 1 : (int)unread; // One that the owner marked
    if (c->group) copy(c->name, TALK_NAME, *text(q, 3) ? text(q, 3) : T("Group"));
    else {
        copy(c->number, TALK_NUMBER, text(q, 13));
        person_name(c->number, *text(q, 14) ? text(q, 14) : text(q, 3), c->name);
    }
    words_of(c->type, text(q, 17), text(q, 18), text(q, 19), c->last, TALK_START);
    if (c->group && c->state == TALK_RECEIVED && c->when && c->type != TALK_NEWS) name_of(text(q, 17), c->who);
    if (*text(q, 11)) {
        c->draft = true;
        copy(c->last, TALK_START, text(q, 11));
        if (!c->when) c->when = number(q, 12) * 1000;
    }
}

static void read_chats(void)
{
    static int room;
    sqlite3_stmt *q = ask(CHAT "WHERE NOT c.gone AND m.id IS NOT NULL OR c.draft <> ''", "");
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
        give_chat(q, c);
        l.unread += c->unread && !c->muted && !c->archived;
    }
    // Half a list, since the service was writing for so long. Once more then.
    if (!q || sqlite3_finalize(q) == SQLITE_OK) l.chat_count = n; else l.later = true;
    l.stale = false;
}

static void look(void)
{
    memset(l.names, 0, sizeof l.names);
    static const int standard[TALK_CHOICES] = { 0, 1, 1, 1 };
    memcpy(l.choices, standard, sizeof standard);
    memset(l.in, 0, sizeof l.in);
    sqlite3_stmt *q = ask("SELECT name, value FROM choice", "");
    while (row(q)) {
        if (number(q, 0) >= SIGNED_IN && number(q, 0) < SIGNED_IN + TALK_NETS) l.in[number(q, 0) - SIGNED_IN] = number(q, 1);
        else if (number(q, 0) >= 0 && number(q, 0) < TALK_CHOICES) l.choices[number(q, 0)] = (int)number(q, 1);
    }
    sqlite3_finalize(q);
    l.stale = l.changed = true;
    l.later = false;
    l.counted.chat = 0;
    l.looked_at = l.now;
}

// --- the accounts ---

void talk_account(enum talk_net net, struct talk_account *out)
{
    *out = l.account[net];
    if (l.fd < 0) {
        out->link = l.missing ? TALK_ABSENT : l.in[net] ? TALK_IN : TALK_OUT;
        out->online = TALK_OFFLINE;
        out->loading = -1;
    }
    int64_t left = out->wait - (l.now - l.account_at[net])/1000;
    out->wait = left > 0 ? (int)left : 0;
}
void talk_status(struct talk_status *out)
{
    *out = (struct talk_status){ .there = l.fd >= 0 || !l.missing, .online = TALK_ONLINE, .loading = -1, .full = l.full, .size = l.size };
    for (int i = 0; i < TALK_NETS; ++i) {
        struct talk_account a;
        talk_account((enum talk_net)i, &a);
        if (a.link != TALK_IN && !(a.link == TALK_ABSENT && l.in[i])) continue;
        ++out->accounts;
        if (a.online < out->online) out->online = a.online;
        if (a.loading >= 0) out->loading = a.loading;
    }
    if (!out->accounts) out->online = TALK_OFFLINE;
}

// Which country a number without a code is from
static int country(void)
{
    struct phone_status s;
    phone_status(&s);
    return s.country > 0 ? s.country : 0;
}
// Until the service says more
static struct talk_account *busy(enum talk_net net)
{
    struct talk_account *a = &l.account[net];
    if (a->link != TALK_IN) a->link = TALK_JOINING;
    a->step = TALK_BUSY;
    a->trouble = TALK_FINE;
    l.changed = true;
    return a;
}
void talk_join(enum talk_net net, const char *number)
{
    *busy(net) = (struct talk_account){ .link = TALK_JOINING, .loading = -1 };
    MUST("join\n%d\n%s\n%d", net, number ? number : "", country());
}
void talk_answer(enum talk_net net, enum talk_step step, const char *said) { busy(net); MUST("answer\n%d\n%d\n%s", net, step, said); }
void talk_other_way(enum talk_net net) { MUST("other-way\n%d", net); }
void talk_join_stop(enum talk_net net) { MUST("join-stop\n%d", net); }
void talk_sign_out(enum talk_net net) { MUST("sign-out\n%d", net); }

// --- chats ---

static void with_writer(struct talk_chat *c)
{
    *c->typing = 0;
    for (int i = 0; i < WRITERS; ++i) if (l.writers[i].chat == c->id) copy(c->typing, TALK_NAME, l.writers[i].name);
}
const struct talk_chat *net_chats(int *count)
{
    if (l.stale) read_chats();
    for (int i = 0; i < l.chat_count; ++i) with_writer(&l.chats[i]);
    *count = l.chat_count;
    return l.chats;
}
bool net_chat(int64_t id, struct talk_chat *out)
{
    if (l.stale) read_chats();
    for (int i = 0; i < l.chat_count; ++i) if (l.chats[i].id == id) { *out = l.chats[i]; with_writer(out); return true; }
    // One without any message isn't in the list yet.
    sqlite3_stmt *q = ask(CHAT "WHERE c.id = ?", "i", id);
    bool found = row(q);
    if (found) { give_chat(q, out); with_writer(out); }
    sqlite3_finalize(q);
    return found;
}
int net_unread(void) { if (l.stale) read_chats(); return l.unread; }

void net_open(int64_t chat)
{
    if (l.open == chat) return;
    l.open = chat;
    l.older.chat = 0;
    TELL("open\n%lld", (long long)chat);
}
void net_typing(int64_t chat)
{
    if (!chat || (l.typing_at && l.now - l.typing_at < 1000)) return;
    l.typing_at = l.now;
    TELL("typing\n%lld", (long long)chat);
}

void net_draft(int64_t chat, char out[TALK_TEXT])
{
    *out = 0;
    sqlite3_stmt *q = ask("SELECT draft FROM chat WHERE id = ?", "i", chat);
    if (row(q)) copy(out, TALK_TEXT, text(q, 0));
    sqlite3_finalize(q);
    if (!l.draft || l.draft_chat != chat) return;
    if (strcmp(out, l.draft)) copy(out, TALK_TEXT, l.draft); // Saved a moment ago
    else { free(l.draft); l.draft = NULL; }
}
void net_draft_save(int64_t chat, const char *said)
{
    free(l.draft);
    l.draft = strdup(said);
    l.draft_chat = chat;
    MUST("draft\n%lld\n%s", (long long)chat, said);
}
void net_mark(int64_t chat, enum talk_mark mark, bool on)
{
    static const char *const names[] = { [TALK_ARCHIVE] = "archive", [TALK_PIN] = "pin", [TALK_MUTE] = "mute", [TALK_UNREAD] = "unread", [TALK_BLOCK] = "block" };
    MUST("mark\n%lld\n%s\n%d", (long long)chat, names[mark], on);
}
void net_clear(int64_t chat) { MUST("clear\n%lld", (long long)chat); }
void talk_leave(int64_t chat) { MUST("leave\n%lld", (long long)chat); }
void talk_vanish(int64_t chat, int seconds) { MUST("vanish\n%lld\n%d", (long long)chat, seconds); }

// What has no use later, since the owner waits for the answer
static void search(char *what)
{
    l.search = what && pass(what, -1) ? TALK_ASKING : TALK_NO_ANSWER;
    memset(l.found, 0, sizeof l.found);
    free(what);
}
void net_find(const char *number) { search(words("find\n%s\n%d", number, country())); }
enum talk_search net_found(int64_t chat[TALK_NETS])
{
    enum talk_search was = l.search;
    memcpy(chat, l.found, sizeof l.found);
    if (was != TALK_ASKING) l.search = TALK_IDLE;
    return was;
}
void net_group(enum talk_net net, const char *name, const char *const *numbers, int count)
{
    char *all = words("group\n%d\n%d\n%s", net, country(), name);
    for (int i = 0; i < count && all; ++i) {
        char *more = words("%s\n%s", all, numbers[i]);
        free(all);
        all = more;
    }
    search(all);
}
void talk_group_name(int64_t chat, const char *name) { MUST("group-name\n%lld\n%s", (long long)chat, name); }
void talk_group_add(int64_t chat, const char *number) { MUST("group-add\n%lld\n%d\n%s", (long long)chat, country(), number); }
void talk_group_remove(int64_t chat, int64_t member) { MUST("group-remove\n%lld\n%lld", (long long)chat, (long long)member); }

bool talk_info(int64_t chat, struct talk_info *out)
{
    static int64_t asked;
    *out = (struct talk_info){0};
    sqlite3_stmt *q = ask("SELECT c.about, c.vanish, c.blocked, c.admin, max(c.people, (SELECT count(*) FROM member WHERE chat = c.id)), c.may_add, c.may_name, c.safety"
                          " FROM chat c WHERE c.id = ?", "i", chat);
    bool found = row(q);
    if (found) {
        copy(out->about, sizeof out->about, text(q, 0));
        out->vanish = (int)number(q, 1);
        out->blocked = number(q, 2);
        out->admin = number(q, 3);
        out->members = (int)number(q, 4);
        out->may_add = number(q, 5);
        out->may_name = number(q, 6);
        copy(out->safety, sizeof out->safety, text(q, 7));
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
    sqlite3_stmt *q = ask("SELECT m.who, m.admin, p.number, p.name, p.id FROM member m LEFT JOIN person p ON p.key = m.who WHERE m.chat = ?"
                          " ORDER BY m.who = '', m.admin DESC, p.name = '', p.name, p.id LIMIT 1 OFFSET ?", "ii", chat, (int64_t)i);
    bool found = row(q);
    if (found) {
        out->me = !*text(q, 0);
        out->admin = number(q, 1);
        copy(out->number, TALK_NUMBER, text(q, 2));
        out->id = number(q, 4);
        if (!out->me) person_name(out->number, text(q, 3), out->name);
    }
    sqlite3_finalize(q);
    return found;
}

// --- messages ---

#define MESSAGE "SELECT m.id, m.at, m.kind, m.state, m.starred, m.edited, m.forwarded, m.heard, m.sender, m.text, m.name, m.seconds, m.bytes, m.file," \
                " m.width, m.height, m.quote_sender, m.quote_kind, m.quote_text, m.chat, m.once, m.video FROM message m JOIN chat c ON c.id = m.chat "
static void give(sqlite3_stmt *q, struct talk_message *m)
{
    *m = (struct talk_message){ .id = number(q, 0), .when = number(q, 1) * 1000, .type = (enum talk_type)number(q, 2), .state = (enum talk_state)number(q, 3),
        .starred = number(q, 4), .edited = number(q, 5), .forwarded = number(q, 6), .heard = number(q, 7), .seconds = (int)number(q, 11), .bytes = number(q, 12),
        .file = (enum talk_file)number(q, 13), .width = (int)number(q, 14), .height = (int)number(q, 15),
        .once = number(q, 20), .video = number(q, 21) };
    if (*text(q, 8)) name_of(text(q, 8), m->from);
    words_of(m->type, text(q, 8), text(q, 9), text(q, 10), m->text, TALK_TEXT);
    if (sqlite3_column_type(q, 16) != SQLITE_NULL) {
        name_of(text(q, 16), m->quote_from);
        m->quote_type = (enum talk_type)number(q, 17);
        words_of(m->quote_type, text(q, 16), text(q, 18), text(q, 18), m->quote, TALK_START);
    }
    sqlite3_stmt *r = ask("SELECT emoji, sum(count) FROM reaction WHERE message = ? GROUP BY emoji ORDER BY sum(count) DESC, min(at)", "i", m->id);
    while (row(r)) {
        m->reacted += (int)number(r, 1);
        if (strlen(m->reactions) + strlen(text(r, 0)) < TALK_EMOJI) strcat(m->reactions, text(r, 0));
    }
    sqlite3_finalize(r);
}
#define SEEN "FROM message m JOIN chat c ON c.id = m.chat WHERE m.rank >= c.window AND m.chat = ?"
int net_message_count(int64_t chat)
{
    if (l.counted.chat != chat) {
        l.counted.count = (int)single(ask("SELECT count(*) " SEEN, "i", chat), 0);
        l.counted.chat = chat;
    }
    return l.counted.count;
}

// The network has more of them than this phone. They're asked for before the owner gets there.
static void want_older(int64_t chat, int back)
{
    int count = net_message_count(chat);
    if (back + PAGE < count || (l.older.chat == chat && l.older.count == count && l.now - l.older.at < PATIENCE)) return;
    l.older.chat = chat;
    l.older.count = count;
    l.older.at = l.now;
    if (single(ask("SELECT older FROM chat WHERE id = ?", "i", chat), 0)) TELL("older\n%lld", (long long)chat);
}
bool net_message(int64_t chat, int back, struct talk_message *out)
{
    sqlite3_stmt *q = ask(MESSAGE "WHERE m.chat = ? AND m.rank >= c.window ORDER BY m.rank DESC, m.id DESC LIMIT 1 OFFSET ?", "ii", chat, (int64_t)back);
    bool found = row(q);
    if (found) give(q, out);
    sqlite3_finalize(q);
    if (found && chat == l.open) want_older(chat, back);
    return found;
}
int net_message_back(int64_t chat, int64_t id)
{
    return (int)single(ask("SELECT (SELECT count(*) FROM message n WHERE n.chat = m.chat AND (n.rank, n.id) > (m.rank, m.id)) " SEEN " AND m.id = ?", "ii", chat, id), -1);
}
int talk_past_calls(void) { return (int)single(ask("SELECT count(*) FROM message WHERE kind = 11", ""), 0); } // TALK_CALL, as its index has it
bool talk_past_call(int i, int64_t *chat, struct talk_message *out)
{
    sqlite3_stmt *q = ask(MESSAGE "WHERE m.kind = 11 ORDER BY m.at DESC, m.id DESC LIMIT 1 OFFSET ?", "i", (int64_t)i);
    bool found = row(q);
    if (found) { *chat = number(q, 19); give(q, out); }
    sqlite3_finalize(q);
    return found;
}
int net_starred_count(void) { return (int)single(ask("SELECT count(*) FROM message WHERE starred", ""), 0); }
bool net_starred(int i, int64_t *chat, struct talk_message *out)
{
    sqlite3_stmt *q = ask(MESSAGE "WHERE m.starred ORDER BY m.at DESC, m.id DESC LIMIT 1 OFFSET ?", "i", (int64_t)i);
    bool found = row(q);
    if (found) { *chat = number(q, 19); give(q, out); }
    sqlite3_finalize(q);
    return found;
}

void net_send(int64_t chat, const char *said, int64_t answers) { MUST("send\n%lld\n%lld\n%s", (long long)chat, (long long)answers, said); }
void net_send_place(int64_t chat, double latitude, double longitude) { MUST("place\n%lld\n%.6f\n%.6f", (long long)chat, latitude, longitude); }
void net_send_person(int64_t chat, const char *name, const char *number) { MUST("person\n%lld\n%s\n%s", (long long)chat, number, name); }
void net_retry(int64_t message) { MUST("retry\n%lld", (long long)message); }
void talk_edit(int64_t message, const char *said) { MUST("edit\n%lld\n%s", (long long)message, said); }
void net_delete(int64_t message, bool everyone) { MUST("delete\n%lld\n%d", (long long)message, everyone); }
void talk_react(int64_t message, const char *emoji) { MUST("react\n%lld\n%s", (long long)message, emoji); }
void net_star(int64_t message, bool on) { MUST("star\n%lld\n%d", (long long)message, on); }
void net_forward(int64_t message, int64_t chat) { MUST("forward\n%lld\n%lld", (long long)message, (long long)chat); }

bool talk_poll(int64_t message, struct talk_poll *out)
{
    *out = (struct talk_poll){ .many = single(ask("SELECT many FROM message WHERE id = ?", "i", message), 0) };
    sqlite3_stmt *q = ask("SELECT text, votes, mine FROM answer WHERE message = ? ORDER BY n LIMIT 12", "i", message);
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
    static const char *const ends[] = { [TALK_PHOTO] = "jpg", [TALK_STICKER] = "webp", [TALK_VIDEO] = "mp4", [TALK_GIF] = "mp4", [TALK_VOICE] = "ogg", [TALK_SOUND] = "ogg" };
    if (m.type == TALK_FILE) copy(name, sizeof name, m.text + strspn(m.text, "."));
    else snprintf(name, sizeof name, "Messages %lld.%s", (long long)message, m.type <= TALK_GIF && ends[m.type] ? ends[m.type] : "bin");
    for (char *c = name; *c; ++c) if (*c == '/' || (unsigned char)*c < ' ') *c = '_';
    snprintf(path, TALK_PATH, TALK_LINKS "/%s", *name ? name : "Messages");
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
    if (view->message != l.view.message) l.screen.width = 0;
    l.view = *view;
    show();
}
static const uint16_t *pixels(const struct screen *s, int most, int *width, int *height)
{
    *width = s->width;
    *height = s->height;
    return s->pixels && s->width ? s->pixels + s->slot * most : NULL;
}
const uint16_t *talk_shown(int *width, int *height) { return pixels(&l.screen, PIXELS, width, height); }

bool talk_pick(const char *path)
{
    int file = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    bool gone = file >= 0 && pass("pick", file);
    if (file >= 0) close(file);
    l.picked = gone ? TALK_PICKING : TALK_NO_PHOTO;
    return gone;
}
enum talk_picked talk_picked(bool *film) { *film = l.film; return l.picked; }
void talk_send_picked(int64_t chat, const char *caption, int64_t answers)
{
    MUST("picked\n%lld\n%lld\n%s", (long long)chat, (long long)answers, caption);
    l.picked = TALK_NOT_PICKED;
}

// --- the camera, and short films ---

void talk_camera(struct talk_camera *out)
{
    *out = l.camera;
    if (out->filming) out->ms = (int)(l.now - l.film_at);
}
void talk_camera_open(void)
{
    l.picked = TALK_NOT_PICKED;
    l.camera = (struct talk_camera){ .failed = l.fd < 0 };
    TELL("camera\n1");
}
void talk_camera_close(void) { l.camera = (struct talk_camera){0}; TELL("camera\n0"); }
void talk_camera_snap(void) { l.picked = TALK_PICKING; TELL("snap"); }
void talk_camera_film(bool on)
{
    if (!on) l.picked = TALK_PICKING;
    TELL("film\n%d", on);
}

static void no_gifs(void)
{
    for (int i = 0; i < GIFS; ++i) if (l.gif[i].pixels) munmap((void *)l.gif[i].pixels, (size_t)l.gif[i].pictures * TALK_GIF_W * TALK_GIF_H * 2);
    memset(l.gif, 0, sizeof l.gif);
    l.gif_count = 0;
}
enum talk_search talk_gifs(int *count) { *count = l.gif_count; return l.gifs; }
void talk_gifs_find(const char *said)
{
    no_gifs();
    char *w = words("gifs\n%s", said);
    l.gifs = w && pass(w, -1) ? TALK_ASKING : TALK_NO_ANSWER;
    free(w);
}
bool talk_gif(int i, int64_t now, uint16_t rgb565[TALK_GIF_W * TALK_GIF_H])
{
    enum { ONE = TALK_GIF_W * TALK_GIF_H };
    if (i < 0 || i >= GIFS) return false;
    if (!l.gif[i].pixels) {
        // Only what is looked at is loaded.
        if (!l.gif[i].asked) TELL("gif-show\n%d", i);
        l.gif[i].asked = true;
        return false;
    }
    memcpy(rgb565, l.gif[i].pixels + now / l.gif[i].each % l.gif[i].pictures * ONE, ONE * sizeof *rgb565);
    return true;
}
void talk_send_gif(int64_t chat, int i, int64_t answers) { MUST("gif\n%lld\n%lld\n%d", (long long)chat, (long long)answers, i); }

// --- sounds and calls ---

void talk_audio(struct talk_audio *out) { *out = l.audio; }
void talk_play(int64_t message) { TELL("play\n%lld", (long long)message); }
void talk_play_from(int ms) { l.audio.ms = ms; TELL("seek\n%d", ms); }
void talk_play_stop(void) { TELL("play-stop"); }
void talk_record(void) { l.audio = (struct talk_audio){ .recording = true }; TELL("record"); }
void talk_record_stop(void) { TELL("record-stop"); }
void talk_record_drop(void) { TELL("record-drop"); }
void talk_record_send(int64_t chat) { MUST("voice\n%lld", (long long)chat); }

bool talk_call(struct talk_call *out) { *out = l.call; return l.call.state != TALK_NO_CALL; }
void talk_dial(int64_t chat, bool video) { TELL("dial\n%lld\n%d", (long long)chat, video); }
void talk_pick_up(void) { TELL("pick-up"); }
void talk_hang_up(void) { TELL("hang-up"); }
void talk_mute(bool on) { l.call.muted = on; TELL("call-mute\n%d", on); }
void talk_speaker(bool on) { l.call.route = on ? ROUTE_SPEAKER : ROUTE_EARPIECE; TELL("call-speaker\n%d", on); }
void talk_call_camera(bool on) { l.call.camera = on; TELL("call-camera\n%d", on); }
const uint16_t *talk_call_view(bool own, int *width, int *height)
{
    return own ? pixels(&l.own, TALK_OWN_W * TALK_OWN_H, width, height) : pixels(&l.theirs, PIXELS, width, height);
}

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
    if (kind < 0 || kind > TALK_ASKS) return;
    if (l.event_count == EVENTS) memmove(l.events, l.events + 1, (size_t)--l.event_count * sizeof *l.events);
    struct talk_event *e = &l.events[l.event_count++];
    *e = (struct talk_event){ .kind = kind, .chat = num(w, 1), .net = (enum talk_net)(num(w, 3) & 1) };
    struct talk_chat c = {0};
    struct talk_message m;
    l.stale = true;
    if (net_chat(e->chat, &c)) copy(e->name, TALK_NAME, c.name);
    sqlite3_stmt *q = ask(MESSAGE "WHERE m.id = ?", "i", num(w, 2));
    if (row(q)) {
        give(q, &m);
        e->type = m.type;
        copy(e->text, TALK_START, m.text);
        if (c.group) copy(e->who, TALK_NAME, m.from);
    }
    sqlite3_finalize(q);
}

static void on_account(const char *w)
{
    enum talk_net net = (enum talk_net)(num(w, 0) & 1);
    struct talk_account *a = &l.account[net];
    *a = (struct talk_account){ .link = (enum talk_link)(num(w, 1) & 3), .online = (enum talk_online)(num(w, 2) % (TALK_ONLINE + 1)),
        .trouble = (enum talk_trouble)(num(w, 3) % (TALK_NOT_BUILT + 1)), .step = (enum talk_step)(num(w, 4) % (TALK_FIRST_NAME + 1)),
        .way = (enum talk_way)(num(w, 5) % (TALK_BY_EMAIL + 1)), .other = (enum talk_way)(num(w, 6) % (TALK_BY_EMAIL + 1)),
        .digits = (int)num(w, 7), .wait = (int)num(w, 8), .loading = (int)num(w, 9) };
    part(a->hint, sizeof a->hint, w, 10);
    part(a->name, sizeof a->name, w, 11);
    part(a->number, sizeof a->number, w, 12);
    l.account_at[net] = l.now;
}

static void on_call(const char *w)
{
    struct talk_call *c = &l.call;
    *c = (struct talk_call){ .id = (unsigned)num(w, 0), .chat = num(w, 1), .state = (enum talk_call_state)(num(w, 2) % (TALK_OVER + 1)),
        .end = (enum talk_call_end)(num(w, 3) % (TALK_CALL_FAILED + 1)), .video = num(w, 4), .camera = num(w, 5), .muted = num(w, 6),
        .their_camera = num(w, 7), .their_mute = num(w, 8), .route = num(w, 9) ? ROUTE_SPEAKER : ROUTE_EARPIECE, .since = num(w, 10) };
    if (!c->their_camera) l.theirs.width = 0;
    if (!c->camera) l.own.width = 0;
    struct talk_chat chat;
    if (!net_chat(c->chat, &chat)) return;
    c->net = chat.net;
    copy(c->name, TALK_NAME, chat.name);
    copy(c->number, TALK_NUMBER, chat.number);
}

// The service can't make this memory smaller, or the shell would fall over it.
static const uint16_t *shared(int fd, size_t size)
{
    struct stat s;
    int seals = fcntl(fd, F_GET_SEALS);
    if (fstat(fd, &s) || s.st_size != (off_t)size || seals < 0 || !(seals & F_SEAL_SHRINK)) return NULL;
    void *map = mmap(NULL, size, PROT_READ, MAP_SHARED, fd, 0);
    return map == MAP_FAILED ? NULL : map;
}
// Which of them, and how many pixels it has at most
static struct screen *screen(int64_t which, size_t *most)
{
    *most = which == 2 ? TALK_OWN_W * TALK_OWN_H : PIXELS;
    return which == 2 ? &l.own : which == 1 ? &l.theirs : &l.screen;
}

static void hear(const char *w, int file)
{
    const char *rest = line(w, 1);
    size_t n = strcspn(w, "\n"), most;
#define IS(word) (n == sizeof word - 1 && !memcmp(w, word, n))
    if (IS("changed")) { l.later = true; return; }
    l.changed = true;
    if (IS("status")) { l.full = num(rest, 0); l.size = num(rest, 1); }
    else if (IS("account")) on_account(rest);
    else if (IS("typing")) {
        int64_t chat = num(rest, 0);
        char who[KEY];
        part(who, sizeof who, rest, 1);
        int at = 0;
        for (int i = 0; i < WRITERS; ++i) if (l.writers[i].chat == chat) { at = i; break; } else if (!l.writers[i].chat) at = i;
        l.writers[at].chat = *who ? chat : 0;
        if (*who) name_of(who, l.writers[at].name);
    } else if (IS("found")) {
        l.search = (enum talk_search)(num(rest, 0) % (TALK_NO_ANSWER + 1));
        for (int i = 0; i < TALK_NETS; ++i) l.found[i] = num(rest, 1 + i);
    } else if (IS("event")) on_event(rest);
    else if (IS("audio"))
        l.audio = (struct talk_audio){ .message = num(rest, 0), .paused = num(rest, 1), .recording = num(rest, 2), .recorded = num(rest, 3),
                                     .ms = (int)num(rest, 4), .length = (int)num(rest, 5), .level = (int)num(rest, 6) };
    else if (IS("small")) {
        for (int i = 0; i < ASKED; ++i) if (l.asked[i] == num(rest, 0)) l.asked[i] = 0;
        ++l.small_turn;
    } else if (IS("screen")) {
        struct screen *s = screen(num(rest, 0), &most);
        const uint16_t *map = file >= 0 ? shared(file, SCREENS * most * 2) : NULL;
        if (!map) return;
        if (s->pixels) munmap((void *)s->pixels, SCREENS * most * 2);
        *s = (struct screen){ .pixels = map };
    } else if (IS("shown")) {
        int64_t width = num(rest, 0), height = num(rest, 1), slot = num(rest, 2);
        struct screen *s = screen(num(rest, 3), &most);
        if (width > 0 && height > 0 && width <= 320 && height <= 320 && width*height <= (int64_t)most && slot >= 0 && slot < SCREENS) {
            s->width = (int)width;
            s->height = (int)height;
            s->slot = (int)slot;
        }
    } else if (IS("awake")) {
        l.awake = num(rest, 0);
        l.look_at = num(rest, 1) > 0 ? wall() + num(rest, 1)*1000 : 0;
    } else if (IS("picked")) {
        l.picked = num(rest, 0) ? TALK_PICKED : TALK_NO_PHOTO;
        l.film = num(rest, 1);
    } else if (IS("camera")) {
        l.camera = (struct talk_camera){ .there = num(rest, 0), .failed = num(rest, 1), .filming = num(rest, 2) };
        l.film_at = l.now - num(rest, 3);
    } else if (IS("gifs")) {
        l.gifs = (enum talk_search)(num(rest, 0) % (TALK_NO_ANSWER + 1));
        l.gif_count = (int)(num(rest, 1) < 0 ? 0 : num(rest, 1) > GIFS ? GIFS : num(rest, 1));
    } else if (IS("gif") && file >= 0) {
        int64_t i = num(rest, 0), pictures = num(rest, 1), each = num(rest, 2);
        if (i < 0 || i >= GIFS || l.gif[i].pixels || pictures < 1 || pictures > 256 || each < 1) return;
        l.gif[i].pixels = shared(file, (size_t)pictures * TALK_GIF_W * TALK_GIF_H * 2);
        l.gif[i].pictures = (int)pictures;
        l.gif[i].each = (int)(each > 1000 ? 1000 : each);
    } else if (IS("call")) on_call(rest);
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
    for (int i = 0; i < TALK_NETS; ++i) l.account[i] = (struct talk_account){ .link = TALK_OUT, .loading = -1 };
    l.camera = (struct talk_camera){0};
    l.call = (struct talk_call){0};
    if (l.picked == TALK_PICKING) l.picked = TALK_NO_PHOTO;
    if (l.gifs == TALK_ASKING) l.gifs = TALK_NO_ANSWER;
    if (l.search == TALK_ASKING) l.search = TALK_NO_ANSWER;
    memset(l.writers, 0, sizeof l.writers);
    memset(l.asked, 0, sizeof l.asked);
    l.screen.width = l.theirs.width = l.own.width = 0;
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
    for (int i = 0; i < TALK_NETS; ++i) l.account[i].link = l.in[i] ? TALK_IN : TALK_OUT; // It will say more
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

// The service only runs while there's an account or while somebody looks at the tool.
// So it's called then, and left alone otherwise.
static bool busy_there(void)
{
    for (int i = 0; i < TALK_NETS; ++i) if (l.in[i] || (l.fd >= 0 && l.account[i].link > TALK_OUT)) return true;
    return false;
}
static bool wanted(void) { return l.shown || l.waiting_count || busy_there(); }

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
    no_gifs();
    sqlite3_close_v2(l.db);
    l.db = NULL;
}

bool net_update(int64_t now)
{
    l.now = now;
    if (l.fd < 0 && wanted() && now >= l.retry_at) call();
    listen_to_it();
    if (l.fd >= 0 && !wanted()) { hang_up(); l.retry_at = 0; }
    if (l.fd >= 0) pass_waiting();
    if (l.look_at && wall() >= l.look_at) {
        l.look_at = 0;
        TELL("look");                          // It says at once whether the phone has to stay awake for it.
    }
    // Hundreds of chats arrive one after the other after an account was added.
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
