#define _POSIX_C_SOURCE 200809L
#include "fake.h"
#include "net.h"
#include "platform.h"
#include <math.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
enum { CHATS = 24, POSTS = 400, EVENTS = 8, SENT_AFTER = 700, DELIVERED_AFTER = 1600, READ_AFTER = 3200, REPLY_AFTER = 5200,
       TYPING_AFTER = 3600, STEP_AFTER = 1200, CODE_AFTER = 7000, FETCH_MS = 1500, WAIT_S = 40, RING_MS = 900, ANSWER_MS = 3600, OVER_MS = 2000,
       PEOPLE = 9 };
enum { MIN = 60000, HOUR = 60*MIN, DAY = 24*HOUR };
enum picture { NOTHING, LAKE, BALL, CAKE, CAT, ROLL, FACE };

struct post {
    int64_t id, when, at;
    int chat;
    enum talk_type type;
    enum talk_state state;
    enum talk_file file;
    enum picture picture;
    bool starred, edited, forwarded, heard, unread, once, video;
    int seconds, reacted;
    int64_t bytes, answers;
    char from[TALK_NAME], reactions[TALK_EMOJI], *text;
};
struct room {
    struct talk_chat c;
    const char *people[PEOPLE];
    char draft[TALK_TEXT], about[120], invited[PEOPLE][TALK_NAME];
    bool blocked, owner;
    int vanish;
};
static struct {
    bool on, changed;
    struct talk_account account[TALK_NETS];
    struct room rooms[CHATS];
    struct post posts[POSTS]; // Oldest first
    struct talk_event events[EVENTS];
    struct talk_poll poll;
    struct talk_audio audio;
    struct talk_view view;
    enum talk_search search;
    struct talk_call call;
    struct talk_camera camera;
    enum talk_picked picked;
    enum picture shot;
    enum talk_search gifs;
    int64_t id, now, step_at[TALK_NETS], wait_from[TALK_NETS], found_at, reply_at, sound_at, call_at, film_at, gifs_at, found[TALK_NETS];
    int room_count, post_count, event_count, front, reply_to, choices[TALK_CHOICES];
    unsigned calls;
    bool shot_film;
} f;
int fake_talk_reads;
char fake_talk_last[64];

__attribute__((format(printf, 1, 2))) static void did(const char *form, ...)
{
    va_list list;
    va_start(list, form);
    vsnprintf(fake_talk_last, sizeof fake_talk_last, form, list);
    va_end(list);
    f.changed = true;
}
static void copy(char *out, int size, const char *in) { snprintf(out, (size_t)size, "%s", in); }

// --- the accounts ---

void talk_account(enum talk_net net, struct talk_account *out)
{
    *out = f.account[net];
    int64_t left = out->other ? WAIT_S - (f.now - f.wait_from[net])/1000 : 0;
    out->wait = left > 0 ? (int)left : 0;
}
static bool in(enum talk_net net) { return f.account[net].link == TALK_IN; }
void talk_status(struct talk_status *out)
{
    *out = (struct talk_status){ .there = f.account[0].link != TALK_ABSENT, .online = TALK_ONLINE, .loading = -1 };
    for (int i = 0; i < TALK_NETS; ++i) {
        if (!in(i)) continue;
        ++out->accounts;
        if (f.account[i].online < out->online) out->online = f.account[i].online;
        if (f.account[i].loading >= 0) out->loading = f.account[i].loading;
    }
    if (!out->accounts) out->online = TALK_OFFLINE;
    for (int i = 0; i < f.post_count; ++i) if (f.posts[i].file == TALK_HERE) out->size += f.posts[i].bytes;
}
void fake_talk_link(enum talk_net net, enum talk_link link, enum talk_trouble trouble)
{
    struct talk_account *a = &f.account[net];
    *a = (struct talk_account){ .link = link, .trouble = trouble, .online = link == TALK_IN ? TALK_ONLINE : TALK_OFFLINE, .loading = -1 };
    if (link == TALK_IN) {
        copy(a->name, TALK_NAME, "Robin");
        copy(a->number, TALK_NUMBER, "07700 900811");
    }
    f.step_at[net] = 0;
    f.changed = true;
}
void fake_talk_all(enum talk_link link, enum talk_trouble trouble) { for (int i = 0; i < TALK_NETS; ++i) fake_talk_link(i, link, trouble); }
void fake_talk_online(enum talk_online online) { for (int i = 0; i < TALK_NETS; ++i) if (in(i)) f.account[i].online = online; f.changed = true; }
static void busy(enum talk_net net) { f.account[net].step = TALK_BUSY; f.account[net].trouble = TALK_FINE; f.step_at[net] = f.now + STEP_AFTER; }
void talk_join(enum talk_net net, const char *number)
{
    fake_talk_link(net, TALK_JOINING, TALK_FINE);
    copy(f.account[net].number, TALK_NUMBER, number);
    busy(net);
    did("join %d %s", net, number);
}
// What comes after the last step: for Signal the puzzle, a code that reads itself, and
// for Telegram a code from another device and a password.
static void step(enum talk_net net)
{
    struct talk_account *a = &f.account[net];
    enum talk_step was = a->step;
    f.step_at[net] = 0;
    f.changed = true;
    if (was == TALK_BUSY && !a->way && net == TALK_SIGNAL && !*a->hint) { a->step = TALK_HUMAN; return; }
    if (was == TALK_BUSY && !a->way) {
        a->step = TALK_CODE;
        a->digits = net == TALK_SIGNAL ? 6 : 5;
        a->way = net == TALK_SIGNAL ? TALK_BY_TEXT : TALK_BY_APP;
        a->other = net == TALK_SIGNAL ? TALK_BY_CALL : TALK_BY_TEXT;
        *a->hint = 0;
        f.wait_from[net] = f.now;
        if (net == TALK_SIGNAL) f.step_at[net] = f.now + CODE_AFTER;
    } else if (was == TALK_BUSY && net == TALK_TELEGRAM && !*a->name) {
        a->step = TALK_PASSWORD;
        copy(a->hint, TALK_HINT, "the first boat");
        copy(a->name, TALK_NAME, "Robin");
    } else fake_talk_start(f.now);
}
void talk_answer(enum talk_net net, enum talk_step what, const char *said)
{
    struct talk_account *a = &f.account[net];
    did("answer %d %d %.40s", net, what, said);
    if (what == TALK_CODE && !strcmp(said, "00000")) { a->trouble = TALK_WRONG; return; }
    if (what == TALK_HUMAN && a->link == TALK_JOINING) copy(a->hint, TALK_HINT, "solved");
    busy(net);
    if (a->link == TALK_IN) f.step_at[net] = 0;
}
void talk_other_way(enum talk_net net) { f.account[net].trouble = TALK_FINE; f.account[net].way = f.account[net].other; f.account[net].other = TALK_NO_WAY; did("other %d", net); }
void talk_join_stop(enum talk_net net) { fake_talk_link(net, TALK_OUT, TALK_FINE); did("stop"); }
static void drop(int i);
void talk_sign_out(enum talk_net net)
{
    fake_talk_link(net, TALK_OUT, TALK_FINE);
    for (int i = f.post_count - 1; i >= 0; --i) if (f.rooms[f.posts[i].chat - 1].c.net == net) drop(i);
    did("out %d", net);
}

// --- chats ---

static struct room *room(int64_t id) { return id > 0 && id <= f.room_count ? &f.rooms[id - 1] : NULL; }
static struct post *post(int64_t id)
{
    for (int i = 0; i < f.post_count; ++i) if (f.posts[i].id == id) return &f.posts[i];
    return NULL;
}
static void fill(struct room *r)
{
    struct talk_chat *c = &r->c;
    char name[PHONE_NAME];
    if (*c->number && phone_name(c->number, name)) copy(c->name, TALK_NAME, name);
    c->unread = 0;
    c->state = TALK_RECEIVED;
    c->type = TALK_WORDS;
    *c->last = *c->who = 0;
    for (int i = 0; i < f.post_count; ++i) {
        struct post *p = &f.posts[i];
        if (p->chat != c->id) continue;
        c->unread += p->unread;
        c->when = p->when;
        c->type = p->type;
        c->state = p->state;
        c->seconds = p->seconds;
        c->video = p->video;
        copy(c->last, TALK_START, p->text);
        copy(c->who, TALK_NAME, c->group ? p->from : "");
    }
    c->draft = *r->draft;
    if (c->draft) copy(c->last, TALK_START, r->draft);
}
const struct talk_chat *net_chats(int *count)
{
    static struct talk_chat list[CHATS];
    *count = 0;
    for (int i = 0; i < f.room_count; ++i) {
        fill(&f.rooms[i]);
        if (in(f.rooms[i].c.net) && f.rooms[i].c.when) list[(*count)++] = f.rooms[i].c;
    }
    return list;
}
bool net_chat(int64_t id, struct talk_chat *out)
{
    struct room *r = room(id);
    if (!r) return false;
    fill(r);
    *out = r->c;
    return true;
}
int net_unread(void)
{
    int n = 0, count;
    const struct talk_chat *c = net_chats(&count);
    for (int i = 0; i < count; ++i) n += c[i].unread && !c[i].muted && !c[i].archived;
    return n;
}
void net_open(int64_t chat)
{
    bool news = f.front != chat;
    f.front = (int)chat;
    for (int i = 0; i < f.post_count; ++i)
        if (f.posts[i].chat == chat && f.posts[i].unread) { f.posts[i].unread = false; news = true; }
    if (chat && room(chat)->c.mentioned) { room(chat)->c.mentioned = false; news = true; }
    if (news) did("open %d", (int)chat);
}
void net_typing(int64_t chat) { copy(fake_talk_last, sizeof fake_talk_last, chat ? "typing" : ""); }
void net_draft(int64_t chat, char out[TALK_TEXT]) { copy(out, TALK_TEXT, room(chat) ? room(chat)->draft : ""); }
void net_draft_save(int64_t chat, const char *text)
{
    if (room(chat)) copy(room(chat)->draft, TALK_TEXT, text);
    f.changed = true;
}
void net_mark(int64_t chat, enum talk_mark mark, bool on)
{
    struct room *r = room(chat);
    if (!r) return;
    bool *bits[] = { &r->c.archived, &r->c.pinned, &r->c.muted, NULL, &r->blocked };
    if (bits[mark]) *bits[mark] = on;
    else for (int i = f.post_count - 1; i >= 0; --i)
        if (f.posts[i].chat == chat) { f.posts[i].unread = on; break; }
    did("mark %d %d %d", (int)chat, mark, on);
}
static void drop(int i)
{
    free(f.posts[i].text);
    memmove(f.posts + i, f.posts + i + 1, (size_t)(--f.post_count - i) * sizeof *f.posts);
}
void net_clear(int64_t chat)
{
    for (int i = f.post_count - 1; i >= 0; --i) if (f.posts[i].chat == chat) drop(i);
    did("clear %d", (int)chat);
}
void talk_leave(int64_t chat) { room(chat)->c.closed = true; did("leave %d", (int)chat); }

static struct room *new_room(enum talk_net net, const char *name, const char *number, const char *about)
{
    if (f.room_count == CHATS) return NULL;
    struct room *r = &f.rooms[f.room_count++];
    *r = (struct room){ .c = { .id = f.room_count, .net = net, .group = !number, .callable = number } };
    copy(r->c.name, TALK_NAME, name);
    copy(r->c.number, TALK_NUMBER, number ? number : "");
    copy(r->about, sizeof r->about, about);
    return r;
}
static int64_t with(enum talk_net net, const char *number)
{
    for (int i = 0; i < f.room_count; ++i)
        if (f.rooms[i].c.net == net && *f.rooms[i].c.number && phone_same_number(f.rooms[i].c.number, number)) return i + 1;
    return 0;
}
// Everybody is on Signal, and some are on Telegram.
void net_find(const char *number)
{
    f.search = TALK_ASKING;
    f.found_at = f.now + 900;
    for (int i = 0; i < TALK_NETS; ++i) {
        f.found[i] = in(i) ? with(i, number) : 0;
        if (!f.found[i] && in(i) && i == TALK_SIGNAL && !phone_same_number(number, FAKE_TALK_LOST)) f.found[i] = new_room(i, number, number, "")->c.id;
    }
    did("find %s", number);
}
enum talk_search net_found(int64_t chat[TALK_NETS])
{
    enum talk_search was = f.search;
    memcpy(chat, f.found, sizeof f.found);
    if (was != TALK_ASKING) f.search = TALK_IDLE;
    return was;
}
static int people(const struct room *r) { int n = 0; while (n < PEOPLE && r->people[n]) ++n; return n; }
static void invite(struct room *r, const char *number)
{
    int n = people(r);
    if (n == PEOPLE) return;
    if (!phone_name(number, r->invited[n])) copy(r->invited[n], TALK_NAME, number);
    r->people[n] = r->invited[n];
}
static struct post *store(int64_t chat, const char *from, enum talk_type type, const char *text, int64_t when);
void net_group(enum talk_net net, const char *name, const char *const *numbers, int count)
{
    struct room *r = new_room(net, name, NULL, "");
    for (int i = 0; i < count; ++i) invite(r, numbers[i]);
    r->owner = true;
    store(r->c.id, "", TALK_NEWS, "You made this group", wall_clock(f.now));
    memset(f.found, 0, sizeof f.found);
    f.found[net] = r->c.id;
    f.search = TALK_ASKING;
    f.found_at = f.now + 900;
    did("group %d %s %d", net, name, count);
}
void talk_group_name(int64_t chat, const char *name) { copy(room(chat)->c.name, TALK_NAME, name); did("name %s", name); }
void talk_group_add(int64_t chat, const char *number) { invite(room(chat), number); did("add %s", number); }
void talk_group_remove(int64_t chat, int64_t member)
{
    struct room *r = room(chat);
    memmove(r->people + member - 1, r->people + member, (size_t)(PEOPLE - member) * sizeof *r->people);
    r->people[PEOPLE - 1] = NULL;
    did("remove %d", (int)member);
}
bool talk_info(int64_t chat, struct talk_info *out)
{
    struct room *r = room(chat);
    if (!r) return false;
    *out = (struct talk_info){ .vanish = r->vanish, .blocked = r->blocked, .admin = r->owner, .may_add = r->owner, .may_name = r->owner,
                             .members = r->c.group ? people(r) + 1 : 0 };
    copy(out->about, sizeof out->about, r->about);
    if (!r->c.group && r->c.net == TALK_SIGNAL) copy(out->safety, sizeof out->safety, "31415 92653 58979 32384 62643 38327 95028 84197 16939 93751 05820 97494");
    return true;
}
bool talk_members(int64_t chat, int i, struct talk_member *out)
{
    struct room *r = room(chat);
    struct talk_info info;
    if (!r || !talk_info(chat, &info) || i >= info.members) return false;
    *out = (struct talk_member){ .id = i + 1, .me = i == info.members - 1 };
    out->admin = r->owner ? out->me : !i;
    if (!out->me) {
        struct contact c;
        copy(out->name, TALK_NAME, r->people[i]);
        for (int k = 0; phone_contacts("", k, &c, 1); ++k) if (!strcmp(c.name, out->name)) copy(out->number, TALK_NUMBER, c.number);
    }
    return true;
}
void talk_vanish(int64_t chat, int seconds) { room(chat)->vanish = seconds; did("vanish %d %d", (int)chat, seconds); }

// --- messages ---

static struct post *at(int64_t chat, int back)
{
    for (int i = f.post_count - 1; i >= 0; --i)
        if (f.posts[i].chat == chat && !back--) return &f.posts[i];
    return NULL;
}
int net_message_count(int64_t chat)
{
    int n = 0;
    for (int i = 0; i < f.post_count; ++i) n += f.posts[i].chat == chat;
    return n;
}
static void give(const struct post *p, struct talk_message *m)
{
    ++fake_talk_reads;
    *m = (struct talk_message){ .id = p->id, .when = p->when, .type = p->type, .state = p->state, .starred = p->starred,
        .edited = p->edited, .forwarded = p->forwarded, .heard = p->heard, .reacted = p->reacted,
        .seconds = p->seconds, .bytes = p->bytes, .file = p->file, .once = p->once, .video = p->video };
    copy(m->from, TALK_NAME, p->from);
    copy(m->text, TALK_TEXT, p->text);
    copy(m->reactions, TALK_EMOJI, p->reactions);
    if (p->picture && !p->once) {
        m->width = p->picture == CAT ? 84 : p->picture == CAKE ? 95 : TALK_SMALL_W;
        m->height = p->picture == CAT ? 84 : TALK_SMALL_H;
    }
    const struct post *q = p->answers ? post(p->answers) : NULL;
    if (!q) return;
    copy(m->quote_from, TALK_NAME, *q->from ? q->from : "You");
    copy(m->quote, TALK_START, q->text);
    m->quote_type = q->type;
}
bool net_message(int64_t chat, int back, struct talk_message *out)
{
    const struct post *p = at(chat, back);
    if (p) give(p, out);
    return p;
}
int net_message_back(int64_t chat, int64_t id)
{
    int back = 0;
    for (int i = f.post_count - 1; i >= 0; --i) {
        if (f.posts[i].chat != chat) continue;
        if (f.posts[i].id == id) return back;
        ++back;
    }
    return -1;
}
static struct post *store(int64_t chat, const char *from, enum talk_type type, const char *text, int64_t when)
{
    if (f.post_count == POSTS) drop(0);
    struct post *p = &f.posts[f.post_count++];
    *p = (struct post){ .id = ++f.id, .chat = (int)chat, .type = type, .text = strdup(text), .when = when, .at = f.now,
                        .state = from ? TALK_RECEIVED : TALK_SENDING };
    copy(p->from, TALK_NAME, from ? from : "");
    f.changed = true;
    return p;
}
static struct talk_event *happened(int kind, int64_t chat)
{
    if (f.event_count == EVENTS) memmove(f.events, f.events + 1, --f.event_count * sizeof *f.events);
    struct talk_event *e = &f.events[f.event_count++];
    *e = (struct talk_event){ .kind = kind, .chat = chat };
    f.changed = true;
    return e;
}
static void tell(int kind, int64_t chat, const char *who, const char *text)
{
    struct talk_event *e = happened(kind, chat);
    fill(room(chat));
    copy(e->name, TALK_NAME, room(chat)->c.name);
    copy(e->who, TALK_NAME, who);
    copy(e->text, TALK_START, text);
}
void fake_talk_text(int chat, const char *from, const char *text)
{
    struct room *r = room(chat);
    fill(r);
    struct post *p = store(chat, from ? from : r->c.name, TALK_WORDS, text, wall_clock(f.now));
    *r->c.typing = 0;
    p->unread = f.front != chat;
    if (r->c.muted || r->c.archived) return;
    tell(TALK_ARRIVED, chat, r->c.group ? from : "", text);
}
static struct post *mine(int64_t chat, enum talk_type type, const char *text)
{
    struct post *p = store(chat, NULL, type, text, wall_clock(f.now));
    *room(chat)->draft = 0;
    f.reply_to = (int)chat;
    f.reply_at = f.now + REPLY_AFTER;
    return p;
}
void net_send(int64_t chat, const char *text, int64_t answers)
{
    mine(chat, TALK_WORDS, text)->answers = answers;
    did("send %d %.40s", (int)chat, text);
}
void talk_send_picked(int64_t chat, const char *caption, int64_t answers)
{
    struct post *p = mine(chat, f.shot_film ? TALK_VIDEO : TALK_PHOTO, caption);
    p->picture = f.shot;
    p->file = TALK_HERE;
    p->seconds = f.shot_film ? 4 : 0;
    p->answers = answers;
    f.picked = TALK_NOT_PICKED;
    did("photo %.40s", caption);
}
void net_send_place(int64_t chat, double latitude, double longitude)
{
    mine(chat, TALK_PLACE, "");
    did("place %.3f %.3f", latitude, longitude);
}
void net_send_person(int64_t chat, const char *name, const char *number)
{
    mine(chat, TALK_PERSON, name);
    did("person %.20s %s", name, number);
}
void net_retry(int64_t message) { struct post *p = post(message); p->state = TALK_SENDING; p->at = f.now; did("retry"); }
void talk_edit(int64_t message, const char *text)
{
    struct post *p = post(message);
    free(p->text);
    p->text = strdup(text);
    p->edited = true;
    did("edit %.40s", text);
}
void net_delete(int64_t message, bool everyone)
{
    struct post *p = post(message);
    if (everyone) {
        p->type = TALK_DELETED;
        p->text[0] = p->reactions[0] = 0;
        p->picture = NOTHING;
    } else drop((int)(p - f.posts));
    did("delete %d", everyone);
}
void talk_react(int64_t message, const char *emoji)
{
    struct post *p = post(message);
    p->reacted += !!*emoji - !!*p->reactions;
    copy(p->reactions, TALK_EMOJI, emoji);
    did("react %s", emoji);
}
void net_star(int64_t message, bool on) { post(message)->starred = on; did("star %d", on); }
void net_forward(int64_t message, int64_t chat)
{
    struct post from = *post(message), *p = mine(chat, from.type, from.text);
    p->picture = from.picture;
    p->forwarded = true;
    did("forward %d", (int)chat);
}
static bool past_call(const struct post *p) { return p->type == TALK_CALL && in(room(p->chat)->c.net); }
int talk_past_calls(void)
{
    int n = 0;
    for (int i = 0; i < f.post_count; ++i) n += past_call(&f.posts[i]);
    return n;
}
bool talk_past_call(int i, int64_t *chat, struct talk_message *out)
{
    for (int k = f.post_count - 1; k >= 0; --k)
        if (past_call(&f.posts[k]) && !i--) { *chat = f.posts[k].chat; give(&f.posts[k], out); return true; }
    return false;
}
int net_starred_count(void)
{
    int n = 0;
    for (int i = 0; i < f.post_count; ++i) n += f.posts[i].starred && in(room(f.posts[i].chat)->c.net);
    return n;
}
bool net_starred(int i, int64_t *chat, struct talk_message *out)
{
    for (int k = f.post_count - 1; k >= 0; --k)
        if (f.posts[k].starred && in(room(f.posts[k].chat)->c.net) && !i--) { *chat = f.posts[k].chat; give(&f.posts[k], out); return true; }
    return false;
}
bool talk_poll(int64_t message, struct talk_poll *out)
{
    *out = f.poll;
    return post(message) && post(message)->type == TALK_POLL;
}
void talk_vote(int64_t message, unsigned options)
{
    (void)message;
    for (int i = 0; i < f.poll.count; ++i) {
        bool on = options >> i & 1;
        f.poll.option[i].votes += on - f.poll.option[i].mine;
        f.poll.option[i].mine = on;
    }
    did("vote %x", options);
}
bool talk_place(int64_t message, double *latitude, double *longitude)
{
    *latitude = 51.5416;
    *longitude = -0.0251;
    return post(message) && post(message)->type == TALK_PLACE;
}
bool talk_person(int64_t message, char name[TALK_NAME], char number[TALK_NUMBER])
{
    copy(name, TALK_NAME, post(message) ? post(message)->text : "");
    copy(number, TALK_NUMBER, "020 7946 0177");
    return post(message) && post(message)->type == TALK_PERSON;
}

// --- pictures, made up from sums ---

static float waves(float x, float seed) { return sinf(x*3.1F + seed) + .5F*sinf(x*7.3F + seed*2) + .22F*sinf(x*17.9F + seed*3); }
static float mix(float a, float b, float t) { return a + (b - a)*(t < 0 ? 0 : t > 1 ? 1 : t); }
static void colour(float out[3], float r, float g, float b, float t)
{
    out[0] = mix(out[0], r, t); out[1] = mix(out[1], g, t); out[2] = mix(out[2], b, t);
}
static float inside(float x, float y, float r) { return (r - sqrtf(x*x + y*y))*40; }
// Both from 0 to 1, and y down
static void lake(float x, float y, float c[3])
{
    float shore = .62F, v = y > shore ? 2*shore - y*1.02F : y, glow = (x - .68F)*(x - .68F)*2 + (v - .44F)*(v - .44F)*5;
    c[0] = mix(64, 250, v*1.7F); c[1] = mix(88, 176, v*1.55F); c[2] = mix(150, 120, v*1.5F);
    colour(c, 255, 238, 190, .75F - glow*4);
    colour(c, 255, 250, 228, inside((x - .68F)*1.33F, v - .40F, .05F));
    colour(c, 120, 108, 140, (v - .47F - .055F*waves(x*1.6F, 1))*60);
    colour(c, 64, 66, 98, (v - .54F - .05F*waves(x*2.2F, 4))*60);
    if (y > shore) {
        float ripple = .5F + .5F*sinf(y*170 + 4*sinf(x*26));
        colour(c, 30, 46, 78, .3F + .25F*ripple*(y - shore)*2);
    }
    colour(c, 18, 26, 30, (y - .93F - .03F*waves(x*3, 2))*50);
    colour(c, 18, 26, 30, (.018F - fabsf(x - .17F))*300 * (y > .3F && y < .97F));
    colour(c, 22, 34, 34, ((y - .2F)*.32F*(.72F + .28F*sinf(y*58)) - fabsf(x - .17F))*90 * (y > .2F && y < .82F));
}
static void ball(float x, float y, float c[3])
{
    float turf = .5F + .5F*sinf(x*310 + 5*sinf(y*90))*sinf(y*170 + 3*sinf(x*60));
    bool sky = y < .3F;
    c[0] = sky ? 176 : mix(46, 92, turf*y); c[1] = sky ? 200 : mix(104, 158, turf*y); c[2] = sky ? 218 : mix(40, 58, turf*y);
    colour(c, 58, 82, 62, sky ? (y - .2F - .03F*waves(x*5, 1))*70 : 0);
    colour(c, 232, 240, 232, (.012F + .02F*y - fabsf(y - .42F - x*.12F))*160);
    float bx = (x - .56F)*1.33F, by = y - .63F;
    colour(c, 26, 58, 28, .7F*inside(bx*.8F + .03F, (by - .2F)*2.6F, .19F));
    float in = inside(bx, by, .2F), light = .72F - (bx + by)*1.3F;
    colour(c, 245*light + 60, 245*light + 60, 240*light + 64, in);
    for (int i = 0; i < 6; ++i) {
        float a = (float)i*1.2566F + .3F, px = i ? .165F*cosf(a) : 0, py = i ? .165F*sinf(a) : 0;
        if (in > 0) colour(c, 34, 36, 42, inside(bx - px, by - py, i ? .055F : .06F));
        if (in > 0 && i) colour(c, 60, 62, 70, (.006F - fabsf(bx*py - by*px)*6)*300 * (bx*px + by*py > 0));
    }
}
static void cake(float x, float y, float c[3])
{
    c[0] = 92; c[1] = 62; c[2] = 48;
    colour(c, 70, 44, 34, .5F + .5F*sinf(y*60 + 2*sinf(x*6)));
    colour(c, 236, 234, 228, inside(x - .5F, (y - .66F)*1.5F, .42F));
    bool body = fabsf(x - .5F) < .3F && y > .42F && y < .7F;
    if (body) colour(c, y < .5F + .025F*sinf(x*50) ? 250 : 196, y < .5F + .025F*sinf(x*50) ? 214 : 132, y < .5F + .025F*sinf(x*50) ? 222 : 84, 1);
    colour(c, 252, 226, 232, inside((x - .5F), (y - .42F)*2.6F, .3F));
    for (int i = 0; i < 5; ++i) {
        float cx = .32F + .09F*(float)i;
        colour(c, 90 + 30*(float)i, 150, 220 - 30*(float)i, (.011F - fabsf(x - cx))*300 * (y > .24F && y < .42F));
        colour(c, 255, 206, 92, inside(x - cx, (y - .2F)*.7F, .018F));
    }
}
static void cat(float x, float y, float c[3])
{
    float px = fabsf(x - .5F);
    float ear = .36F - y + fabsf(px - .25F)*-1.5F;
    colour(c, 240, 166, 72, inside(px, (y - .56F)*1.12F, .36F));
    if (y < .5F) colour(c, 240, 166, 72, (.13F - fabsf(px - .25F) - (.3F - y)*.55F)*40 * (y > .1F) * (ear > -2));
    colour(c, 255, 246, 230, inside(px, (y - .74F)*1.5F, .17F));
    colour(c, 34, 30, 40, inside(px - .15F, y - .52F, .05F));
    colour(c, 255, 255, 255, inside(px - .135F, y - .5F, .016F));
    colour(c, 226, 92, 110, inside(px, (y - .66F)*1.5F, .035F));
    colour(c, 34, 30, 40, (.008F - fabsf(y - .745F - .03F*cosf(px*40)))*200 * (px < .1F));
}
static void face(float x, float y, float c[3])
{
    c[0] = mix(206, 168, y); c[1] = mix(196, 150, y); c[2] = mix(178, 132, y);
    colour(c, 236, 232, 214, (.12F - fabsf(x - .2F))*40 * (y > .06F && y < .4F));
    colour(c, 150, 186, 210, (.1F - fabsf(x - .2F))*60 * (y > .08F && y < .38F));
    colour(c, 48, 84, 104, inside(x - .5F, (y - 1.02F)*1.2F, .4F));
    colour(c, 62, 42, 34, inside(x - .5F, (y - .44F)*1.18F, .27F));
    colour(c, 214, 160, 128, (.085F - fabsf(x - .5F))*60 * (y > .6F && y < .76F));
    colour(c, 232, 182, 148, inside((x - .5F)*1.1F, (y - .5F)*1.1F, .225F));
    if (inside((x - .5F)*1.1F, (y - .5F)*1.1F, .225F) > 0) colour(c, 62, 42, 34, (.35F - y + .16F*(x - .42F))*50);
    float px = fabsf(x - .5F);
    colour(c, 44, 34, 34, inside(px - .085F, (y - .47F)*1.3F, .02F));
    colour(c, 62, 42, 34, (.007F - fabsf(y - .425F + px*.05F))*200 * (px > .05F && px < .125F));
    colour(c, 176, 74, 74, (.009F - fabsf(y - .6F + 2.2F*px*px))*160 * (px < .09F));
}
static float moment; // Of a video, from 0 to 1
static uint16_t pixel(enum picture what, float x, float y, bool *clear)
{
    float c[3] = { 1, 2, 3 };
    if (what == ROLL) { x += .5F - moment; what = BALL; }
    if (what == LAKE) lake(x, y, c);
    else if (what == BALL) ball(x, y, c);
    else if (what == CAKE) cake(x, y, c);
    else if (what == FACE) face(x + .012F*sinf(moment*6.28F), y + .006F*sinf(moment*12.6F), c);
    else cat(x, y, c);
    *clear = what == CAT && c[0] < 2;
    for (int i = 0; i < 3; ++i) c[i] = c[i] < 0 ? 0 : c[i] > 255 ? 255 : c[i];
    return (uint16_t)((int)c[0] >> 3 << 11 | (int)c[1] >> 2 << 5 | (int)c[2] >> 3);
}
static bool from_camera;
bool talk_small(int64_t message, uint16_t *rgb565, int room)
{
    const struct post *p = post(message);
    struct talk_message m;
    if (!p || !p->picture) return false;
    give(p, &m);
    if (m.width * m.height > room) return false;
    for (int y = 0; y < m.height; ++y) for (int x = 0; x < m.width; ++x) {
        bool clear;
        uint16_t c = pixel(p->picture, ((float)x + .5F)/(float)m.width, ((float)y + .5F)/(float)m.height, &clear);
        *rgb565++ = clear ? TALK_CLEAR : c;
    }
    return true;
}
void talk_fetch(int64_t message)
{
    struct post *p = post(message);
    if (p->file != TALK_NOT_HERE) return;
    p->file = TALK_COMING;
    p->at = f.now;
    did("fetch");
}
void talk_show(const struct talk_view *view) { f.view = *view; f.changed = true; }
const uint16_t *talk_shown(int *width, int *height)
{
    static uint16_t *full;
    static struct talk_view drawn;
    struct post choice = { .picture = f.view.message == TALK_PICK ? f.shot : LAKE, .file = TALK_HERE };
    const struct post *p = f.view.message < 0 ? &choice : post(f.view.message);
    if (!p || !p->picture || p->file != TALK_HERE) return NULL;
    float ratio = p->picture == CAT ? 1 : p->picture == CAKE ? .75F : f.view.message == TALK_FINDER || (f.view.message == TALK_PICK && from_camera) ? .92F : 4/3.F;
    if (f.view.turned) ratio = 1/ratio;
    float tall = (float)f.view.width / ratio;
    if (tall > (float)f.view.height) tall = (float)f.view.height;
    int h = (int)(tall*(float)f.view.zoom), w = (int)(tall*ratio*(float)f.view.zoom + .5F), all_w = w, all_h = h;
    if (w > f.view.width) w = f.view.width;
    if (h > f.view.height) h = f.view.height;
    *width = w;
    *height = h;
    struct talk_audio a;
    talk_audio(&a);
    float was = moment;
    moment = p->picture == ROLL && a.length ? (float)a.ms/(float)a.length : .2F;
    if (full && !memcmp(&drawn, &f.view, sizeof drawn) && was == moment) return full;
    drawn = f.view;
    free(full);
    if (!(full = malloc((size_t)(w*h)*2))) return NULL;
    int left = (all_w - w)*f.view.x/100, top = (all_h - h)*f.view.y/100;
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        bool clear;
        float px = ((float)(x + left) + .5F)/(float)all_w, py = ((float)(y + top) + .5F)/(float)all_h;
        uint16_t c = f.view.turned ? pixel(p->picture, py, 1 - px, &clear) : pixel(p->picture, px, py, &clear);
        full[y*w + x] = clear ? 0 : c;
    }
    return full;
}
unsigned talk_small_turn(void) { return 0; }
bool talk_file(int64_t message, char path[TALK_PATH])
{
    const struct post *p = post(message);
    snprintf(path, TALK_PATH, "/tmp/%s", p && p->type == TALK_FILE ? p->text : "Messages 1.jpg");
    did("file");
    return p && p->file == TALK_HERE;
}
bool talk_pick(const char *path)
{
    did("pick %.40s", path);
    f.picked = TALK_PICKED;
    from_camera = false;
    f.shot = LAKE;
    f.shot_film = false;
    return true;
}
enum talk_picked talk_picked(bool *film) { *film = f.shot_film; return f.picked; }
void talk_camera(struct talk_camera *out) { *out = f.camera; if (out->filming) out->ms = (int)(f.now - f.film_at); }
void talk_camera_open(void) { f.camera = (struct talk_camera){ .there = true }; f.picked = TALK_NOT_PICKED; did("camera"); }
void talk_camera_close(void) { f.camera = (struct talk_camera){0}; did("no camera"); }
void talk_camera_snap(void) { talk_pick("camera"); from_camera = true; f.camera.there = false; did("snap"); }
void talk_camera_film(bool on)
{
    f.camera.filming = on;
    f.film_at = f.now;
    if (!on) {
        talk_pick("camera");
        f.shot = ROLL;
        f.shot_film = true;
        f.camera.there = false;
    }
    did("film %d", on);
}
static const enum picture gifs[] = { ROLL, CAT, LAKE, FACE, CAKE, BALL };
enum talk_search talk_gifs(int *count) { *count = f.gifs == TALK_FOUND ? COUNT(gifs) : 0; return f.gifs; }
void talk_gifs_find(const char *words) { f.gifs = TALK_ASKING; f.gifs_at = f.now + 900; did("gifs %.40s", words); }
bool talk_gif(int i, int64_t now, uint16_t rgb565[TALK_GIF_W * TALK_GIF_H])
{
    float was = moment;
    moment = (float)(now % 2000)/2000;
    for (int y = 0; y < TALK_GIF_H; ++y) for (int x = 0; x < TALK_GIF_W; ++x) {
        bool clear;
        uint16_t c = pixel(gifs[i], ((float)x + .5F)/TALK_GIF_W, ((float)y + .5F)/TALK_GIF_H, &clear);
        *rgb565++ = clear ? 0xffff : c;
    }
    moment = was;
    return true;
}
void talk_send_gif(int64_t chat, int i, int64_t answers)
{
    struct post *p = mine(chat, TALK_GIF, "");
    p->picture = gifs[i];
    p->file = TALK_HERE;
    p->answers = answers;
    p->seconds = 2;
    did("gif %d", i);
}

// --- calls ---

bool talk_call(struct talk_call *out) { *out = f.call; return f.call.state != TALK_NO_CALL; }
static void begin(int64_t chat, enum talk_call_state state, bool video)
{
    struct room *r = room(chat);
    fill(r);
    f.call = (struct talk_call){ .id = ++f.calls, .chat = chat, .net = r->c.net, .state = state, .video = video,
                                 .route = video ? ROUTE_SPEAKER : ROUTE_EARPIECE };
    copy(f.call.name, TALK_NAME, r->c.name);
    copy(f.call.number, TALK_NUMBER, r->c.number);
    f.call_at = f.now;
    f.changed = true;
}
static void over(enum talk_call_end end, bool own)
{
    struct post *p = store(f.call.chat, own ? NULL : f.call.name, TALK_CALL, "", wall_clock(f.now));
    p->seconds = f.call.since ? (int)((f.now - f.call.since + 999)/1000) : 0;
    p->video = f.call.video;
    p->heard = !own && end == TALK_HUNG_UP && !p->seconds;
    p->at = 0;
    if (own) p->state = TALK_READ;
    f.call.state = TALK_OVER;
    f.call.end = end;
    f.call_at = f.now;
    f.changed = true;
}
static bool dialled;
void fake_talk_ring(int chat, bool video) { begin(chat, TALK_RINGS, video); dialled = false; }
void fake_talk_gone(void) { bool missed = !f.call.since; int64_t chat = f.call.chat; over(TALK_UNANSWERED, false); if (missed) tell(TALK_MISSED, chat, "", ""); }
void talk_dial(int64_t chat, bool video) { begin(chat, TALK_CALLING, video); dialled = true; did("dial %d %d", (int)chat, video); }
void talk_pick_up(void) { f.call.state = TALK_JOINS; f.call_at = f.now; did("pick up"); }
void talk_hang_up(void) { if (f.call.state && f.call.state != TALK_OVER) over(TALK_HUNG_UP, dialled); did("hang up"); }
void talk_speaker(bool on) { f.call.route = on ? ROUTE_SPEAKER : ROUTE_EARPIECE; did("speaker %d", on); }
void talk_mute(bool on) { f.call.muted = on; did("mute %d", on); }
void talk_call_camera(bool on) { f.call.camera = on; f.call.video |= on; did("own camera %d", on); }
const uint16_t *talk_call_view(bool own, int *width, int *height)
{
    static uint16_t large[240 * 320], small[TALK_OWN_W * TALK_OWN_H];
    int w = *width = own ? TALK_OWN_W : 240, h = *height = own ? TALK_OWN_H : 320;
    if (own ? !f.call.camera : f.call.state != TALK_TALKS || !f.call.their_camera) return NULL;
    uint16_t *to = own ? small : large;
    float was = moment;
    moment = (float)(f.now % 4000)/4000;
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        bool clear;
        *to++ = pixel(own ? LAKE : FACE, ((float)x + .5F)/(float)w, ((float)y + .5F)/(float)h, &clear);
    }
    moment = was;
    return own ? small : large;
}
static void call_goes_on(void)
{
    int64_t age = f.now - f.call_at;
    enum talk_call_state was = f.call.state;
    if (was == TALK_CALLING && age >= RING_MS) f.call.state = TALK_RINGS_THERE;
    else if ((was == TALK_RINGS_THERE && age >= ANSWER_MS) || (was == TALK_JOINS && age >= RING_MS)) {
        f.call.state = TALK_TALKS;
        f.call.since = f.now;
        f.call.their_camera = f.call.video;
    } else if (was == TALK_OVER && age >= OVER_MS) f.call.state = TALK_NO_CALL;
    f.changed |= was != f.call.state || (was == TALK_TALKS && f.call.their_camera);
}

// --- sounds ---

static int heard(void) { return f.audio.ms + (f.audio.paused || f.audio.recorded ? 0 : (int)(f.now - f.sound_at)); }
void talk_audio(struct talk_audio *out)
{
    *out = f.audio;
    if (out->message || out->recording) out->ms = heard();
    if (out->recording) out->level = 30 + (int)(out->ms/7 % 53);
}
void talk_play(int64_t message)
{
    struct post *p = post(message);
    if (f.audio.message != message || !message) f.audio = (struct talk_audio){ .message = message, .length = p ? p->seconds*1000 : 4000 };
    else {
        f.audio.ms = heard();
        f.audio.paused = !f.audio.paused;
    }
    f.sound_at = f.now;
    if (p) p->heard = true;
    did("play");
}
void talk_play_from(int ms)
{
    f.audio.ms = ms < 0 ? 0 : ms > f.audio.length ? f.audio.length : ms;
    f.sound_at = f.now;
    did("from %d", f.audio.ms);
}
void talk_play_stop(void) { f.audio = (struct talk_audio){0}; did("quiet"); }
void talk_record(void) { f.audio = (struct talk_audio){ .recording = true }; f.sound_at = f.now; did("record"); }
void talk_record_stop(void)
{
    f.audio = (struct talk_audio){ .recorded = true, .length = heard(), .ms = heard() };
    did("recorded");
}
void talk_record_drop(void) { f.audio = (struct talk_audio){0}; did("drop"); }
void talk_record_send(int64_t chat)
{
    struct post *p = mine(chat, TALK_VOICE, "");
    p->seconds = (heard() + 500)/1000;
    p->file = TALK_HERE;
    f.audio = (struct talk_audio){0};
    did("voice %d", p->seconds);
}

// --- choices ---

int talk_choice(enum talk_choice choice) { return f.choices[choice]; }
void talk_choose(enum talk_choice choice, int value) { f.choices[choice] = value; did("choose %d %d", choice, value); }
void talk_tidy(void)
{
    for (int i = 0; i < f.post_count; ++i) if (f.posts[i].file == TALK_HERE) f.posts[i].file = TALK_NOT_HERE;
    did("tidy");
}
bool talk_event(struct talk_event *out)
{
    if (!f.event_count) return false;
    *out = f.events[0];
    memmove(f.events, f.events + 1, --f.event_count * sizeof *f.events);
    return true;
}

// --- time ---

static bool due(int64_t at) { return at && f.now >= at; }
bool net_update(int64_t now)
{
    f.now = now;
    if (!f.on) return false;
    for (int i = 0; i < TALK_NETS; ++i) if (due(f.step_at[i])) step(i);
    if (f.call.state) call_goes_on();
    f.changed |= f.camera.there;
    if (due(f.gifs_at)) { f.gifs = TALK_FOUND; f.gifs_at = 0; f.changed = true; }
    if (due(f.found_at)) {
        f.search = f.found[0] || f.found[1] ? TALK_FOUND : TALK_NOT_THERE;
        f.found_at = 0;
        f.changed = true;
    }
    for (int i = 0; i < f.post_count; ++i) {
        struct post *p = &f.posts[i];
        int64_t age = now - p->at;
        enum talk_state state = p->state;
        if (p->file == TALK_COMING && age >= FETCH_MS) { p->file = TALK_HERE; f.changed = true; }
        if (!p->at || p->state == TALK_RECEIVED || p->state == TALK_FAILED || f.account[room(p->chat)->c.net].online != TALK_ONLINE) continue;
        if (state == TALK_SENDING && age >= SENT_AFTER) state = TALK_SENT;
        if (state == TALK_SENT && age >= DELIVERED_AFTER) state = TALK_DELIVERED;
        if (state == TALK_DELIVERED && age >= READ_AFTER) state = TALK_READ;
        if (state != p->state) { p->state = state; f.changed = true; }
    }
    if (f.reply_at && now >= f.reply_at - REPLY_AFTER + TYPING_AFTER && room(f.reply_to) && f.account[room(f.reply_to)->c.net].online == TALK_ONLINE) {
        struct room *r = room(f.reply_to);
        if (!*r->c.typing) {
            fill(r);
            copy(r->c.typing, TALK_NAME, *r->people ? r->people[0] : r->c.name);
            f.changed = true;
        }
        if (now >= f.reply_at) {
            f.reply_at = 0;
            fake_talk_text(f.reply_to, *r->people ? r->people[0] : NULL, "Sounds good 👍");
        }
    }
    if (f.audio.message && !f.audio.paused && heard() >= f.audio.length) talk_play_stop();
    bool changed = f.changed || (f.audio.message && !f.audio.paused) || f.audio.recording;
    f.changed = false;
    return changed;
}
int talk_wait(struct pollfd *peer, int timeout, int64_t now)
{
    (void)now;
    peer->fd = -1;
    if (!f.on) return timeout;
    bool lively = f.reply_at || f.found_at || f.step_at[0] || f.step_at[1] || f.audio.message || f.audio.recording || f.call.state || f.camera.there || f.gifs_at;
    for (int i = 0; i < f.post_count; ++i)
        lively |= f.posts[i].file == TALK_COMING || (f.posts[i].at && f.posts[i].state > TALK_RECEIVED && f.posts[i].state < TALK_READ);
    return lively && (timeout < 0 || timeout > 200) ? 200 : timeout;
}
void talk_start(void) {}
void talk_front(bool shown, bool lit, bool wifi) { (void)shown, (void)lit, (void)wifi; }
bool talk_awake(int64_t *look_at) { *look_at = 0; return false; }
void talk_close(void) {}

void fake_talk_word(const char *word)
{
    static const struct { const char *word; enum talk_step step; } steps[] = {
        { "human", TALK_HUMAN }, { "code", TALK_CODE }, { "pin", TALK_LOCK_PIN }, { "password", TALK_PASSWORD }, { "name", TALK_FIRST_NAME }
    };
    for (int i = 0; i < COUNT(steps); ++i) if (!strcmp(word, steps[i].word)) {
        enum talk_net net = steps[i].step == TALK_PASSWORD ? TALK_TELEGRAM : TALK_SIGNAL;
        fake_talk_link(net, TALK_JOINING, TALK_FINE);
        f.account[net].step = steps[i].step;
        f.account[net].way = TALK_BY_TEXT;
        f.account[net].other = TALK_BY_CALL;
        f.wait_from[net] = f.now;
        copy(f.account[net].number, TALK_NUMBER, "07700 900811");
    }
    if (!strcmp(word, "asks")) {
        f.account[TALK_SIGNAL].step = TALK_HUMAN;
        happened(TALK_ASKS, 0);
    } else if (!strcmp(word, "out")) fake_talk_all(TALK_OUT, TALK_FINE);
    else if (!strcmp(word, "absent")) fake_talk_all(TALK_ABSENT, TALK_FINE);
    else if (!strcmp(word, "offline")) fake_talk_online(TALK_OFFLINE);
    else if (!strcmp(word, "connecting")) fake_talk_online(TALK_CONNECTING);
    else if (!strcmp(word, "online")) fake_talk_online(TALK_ONLINE);
    else if (!strcmp(word, "ring")) fake_talk_ring(FAKE_TALK_SAM, false);
    else if (!strcmp(word, "video")) fake_talk_ring(FAKE_TALK_ALEX, true);
    else if (!strcmp(word, "gone")) fake_talk_gone();
    else if (!strcmp(word, "text")) fake_talk_text(FAKE_TALK_ALEX, NULL, "Kettle is on ☕");
}

// --- the samples ---

static struct post *said(int chat, const char *from, int64_t ago, enum talk_type type, const char *text)
{
    struct post *p = store(chat, from, type, text, wall_clock(f.now) - ago);
    p->at = 0;
    if (!from) p->state = TALK_READ;
    return p;
}

void fake_talk_start(int64_t now)
{
    f.now = now;
    while (f.post_count) free(f.posts[--f.post_count].text);
    f.room_count = f.event_count = 0;
    f.search = TALK_IDLE;
    f.reply_at = f.found_at = 0;
    f.audio = (struct talk_audio){0};
    f.on = true;
    f.call.state = TALK_NO_CALL;
    f.camera = (struct talk_camera){0};
    f.gifs = TALK_IDLE;
    f.gifs_at = 0;
    fake_talk_all(TALK_IN, TALK_FINE);
    f.choices[TALK_RECEIPTS] = f.choices[TALK_LOAD] = f.choices[TALK_GROUPS] = 1;
    static const char *const names[][2] = { { "Mum", "020 7946 0112" }, { "Sunday football", NULL }, { "Alex Morgan", "07700 900142" },
        { "Flat 4B", NULL }, { "Jamie Chen", "07700 900317" }, { "Riley Park", "07700 900468" }, { "Sam Okafor", "07700 900555" },
        { "Élodie Martin", "07700 900623" }, { "Book club", NULL } };
    static const char *const abouts[] = { "Gone to the garden", "Every Sunday at ten, at the park. Bring both shirts.",
        "Available", "Bins: Tuesday. Rent: the first.", "At work", "", "Hello!", "🌊", "One book a month" };
    static const enum talk_net nets[] = { TALK_SIGNAL, TALK_TELEGRAM, TALK_SIGNAL, TALK_SIGNAL, TALK_TELEGRAM, TALK_SIGNAL, TALK_TELEGRAM, TALK_SIGNAL, TALK_TELEGRAM };
    static const char *const people_of[][PEOPLE] = { [FAKE_TALK_FOOTBALL] = { "Alex Morgan", "Riley Park", "Jamie Chen", "Sam Okafor", "Tariq" },
        [FAKE_TALK_FLAT] = { "Jamie Chen", "Élodie Martin" }, [FAKE_TALK_BOOKS] = { "Élodie Martin", "Nora", "Mum" } };
    for (int i = 0; i < COUNT(names); ++i) new_room(nets[i], names[i][0], names[i][1], abouts[i]);
    for (int i = 1; i < COUNT(people_of); ++i) memcpy(room(i)->people, people_of[i], sizeof people_of[i]);
    room(FAKE_TALK_MUM)->c.pinned = true;
    room(FAKE_TALK_FOOTBALL)->c.mentioned = true;
    room(FAKE_TALK_BOOKS)->c.archived = room(FAKE_TALK_BOOKS)->c.muted = true;
    f.poll = (struct talk_poll){ .count = 3, .option = { { "Curry", 2, false }, { "Pizza", 1, true }, { "Something green", 0, false } } };
    struct post *p;
    said(FAKE_TALK_BOOKS, "Nora", 9*(int64_t)DAY, TALK_WORDS, "Next one is at mine.");
    said(FAKE_TALK_ELODIE, "Élodie Martin", 5*DAY, TALK_WORDS, "Did you find the tickets?");
    copy(room(FAKE_TALK_ELODIE)->draft, TALK_TEXT, "Yes! They were in");
    said(FAKE_TALK_SAM, NULL, 3*DAY + 2*HOUR, TALK_WORDS, "I'll ring you tomorrow");
    said(FAKE_TALK_SAM, "Sam Okafor", 2*DAY + 3*HOUR, TALK_CALL, "");
    said(FAKE_TALK_RILEY, "Riley Park", DAY + 5*HOUR, TALK_WORDS, "How was the dentist?");
    p = said(FAKE_TALK_RILEY, "Riley Park", DAY + 4*HOUR, TALK_VOICE, "");
    p->seconds = 42; p->file = TALK_HERE; p->bytes = 84000;
    said(FAKE_TALK_JAMIE, "Jamie Chen", 9*HOUR, TALK_WORDS, "Can you get milk on the way home? And maybe some bread, if they still have the good one.");
    said(FAKE_TALK_JAMIE, NULL, 8*HOUR + 50*MIN, TALK_WORDS, "Got both 🥛");
    said(FAKE_TALK_JAMIE, "Jamie Chen", 8*HOUR + 20*MIN, TALK_WORDS, "For next time: en.wikipedia.org/wiki/Sourdough and www.example.org/starter");
    said(FAKE_TALK_FLAT, "", 7*DAY, TALK_NEWS, "Jamie Chen added you");
    said(FAKE_TALK_FLAT, "Élodie Martin", 8*HOUR, TALK_WORDS, "Friday dinner at ours?");
    said(FAKE_TALK_FLAT, "Jamie Chen", 7*HOUR + 40*MIN, TALK_POLL, "What shall we cook on Friday?");
    said(FAKE_TALK_FLAT, NULL, 7*HOUR, TALK_WORDS, "I'll bring the drinks");
    p = said(FAKE_TALK_ALEX, "Alex Morgan", DAY + 2*HOUR, TALK_FILE, "Cabin booking.pdf");
    p->bytes = 214000;
    said(FAKE_TALK_ALEX, NULL, DAY + HOUR, TALK_WORDS, "Booked! Two nights, and the boat is included.")->starred = true;
    p = said(FAKE_TALK_ALEX, "Alex Morgan", 64*MIN, TALK_PHOTO, "Look at this place!");
    p->picture = LAKE; p->file = TALK_HERE; p->bytes = 180000; copy(p->reactions, TALK_EMOJI, "😍"); p->reacted = 1;
    p = said(FAKE_TALK_ALEX, NULL, 58*MIN, TALK_WORDS, "Wow 😍 is that the view from the cabin?");
    p->answers = p->id - 1;
    p = said(FAKE_TALK_ALEX, "Alex Morgan", 52*MIN, TALK_VOICE, "");
    p->seconds = 12; p->file = TALK_HERE; p->bytes = 24000;
    said(FAKE_TALK_ALEX, "Alex Morgan", 51*MIN, TALK_PLACE, "Lakeside cabin");
    said(FAKE_TALK_ALEX, NULL, 12*MIN, TALK_WORDS, "On my way, there by six 🚗");
    p = said(FAKE_TALK_FOOTBALL, "Tariq", 3*HOUR, TALK_PHOTO, "New match ball!");
    p->picture = BALL; p->file = TALK_HERE; p->bytes = 150000; copy(p->reactions, TALK_EMOJI, "🔥👏"); p->reacted = 4;
    said(FAKE_TALK_FOOTBALL, NULL, 2*HOUR, TALK_WORDS, "Beautiful ⚽");
    p = said(FAKE_TALK_FOOTBALL, "Jamie Chen", 2*HOUR - 5*MIN, TALK_VIDEO, "It rolls!");
    p->picture = ROLL; p->file = TALK_HERE; p->bytes = 1900000; p->seconds = 18;
    said(FAKE_TALK_FOOTBALL, "Riley Park", 9*MIN, TALK_WORDS, "Ten or half past?")->unread = true;
    said(FAKE_TALK_FOOTBALL, "Sam Okafor", 7*MIN, TALK_WORDS, "Ten. I have to leave at twelve.")->unread = true;
    p = said(FAKE_TALK_FOOTBALL, "Alex Morgan", 4*MIN, TALK_WORDS, "@Robin can you bring the pump?");
    p->unread = true;
    said(FAKE_TALK_MUM, NULL, 30*HOUR, TALK_WORDS, "Happy birthday Mum! 🎂🎉");
    p = said(FAKE_TALK_MUM, "Mum", 29*HOUR, TALK_PHOTO, "Thank you love ❤️ It was delicious");
    p->picture = CAKE; p->bytes = 210000;
    p = said(FAKE_TALK_MUM, "Mum", 28*HOUR, TALK_STICKER, "");
    p->picture = CAT; p->file = TALK_HERE; p->bytes = 30000;
    said(FAKE_TALK_MUM, NULL, 27*HOUR, TALK_WORDS, "See you on Sunday");
}
