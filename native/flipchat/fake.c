#define _POSIX_C_SOURCE 200809L
#include "fake.h"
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
    enum fc_type type;
    enum fc_state state;
    enum fc_file file;
    enum picture picture;
    bool starred, edited, forwarded, heard, unread, once, video;
    int seconds, reacted;
    int64_t bytes, answers;
    char from[FC_NAME], reactions[FC_EMOJI], *text;
};
struct room {
    struct fc_chat c;
    const char *people[PEOPLE];
    char draft[FC_TEXT], about[120], invited[PEOPLE][FC_NAME];
    bool blocked, owner;
    int vanish;
};
static struct {
    bool on, changed;
    struct fc_account account[FC_NETS];
    struct room rooms[CHATS];
    struct post posts[POSTS]; // Oldest first
    struct fc_event events[EVENTS];
    struct fc_poll poll;
    struct fc_audio audio;
    struct fc_view view;
    enum fc_search search;
    struct fc_call call;
    struct fc_camera camera;
    enum fc_picked picked;
    enum picture shot;
    enum fc_search gifs;
    int64_t id, now, step_at[FC_NETS], wait_from[FC_NETS], found_at, reply_at, sound_at, call_at, film_at, gifs_at, found[FC_NETS];
    int room_count, post_count, event_count, front, reply_to, choices[FC_CHOICES];
    unsigned calls;
    bool shot_film;
} f;
int fake_fc_reads;
char fake_fc_last[64];

__attribute__((format(printf, 1, 2))) static void did(const char *form, ...)
{
    va_list list;
    va_start(list, form);
    vsnprintf(fake_fc_last, sizeof fake_fc_last, form, list);
    va_end(list);
    f.changed = true;
}
static void copy(char *out, int size, const char *in) { snprintf(out, (size_t)size, "%s", in); }

// --- the accounts ---

void fc_account(enum fc_net net, struct fc_account *out)
{
    *out = f.account[net];
    int64_t left = out->other ? WAIT_S - (f.now - f.wait_from[net])/1000 : 0;
    out->wait = left > 0 ? (int)left : 0;
}
static bool in(enum fc_net net) { return f.account[net].link == FC_IN; }
void fc_status(struct fc_status *out)
{
    *out = (struct fc_status){ .there = f.account[0].link != FC_ABSENT, .online = FC_ONLINE, .loading = -1 };
    for (int i = 0; i < FC_NETS; ++i) {
        if (!in(i)) continue;
        ++out->accounts;
        if (f.account[i].online < out->online) out->online = f.account[i].online;
        if (f.account[i].loading >= 0) out->loading = f.account[i].loading;
    }
    if (!out->accounts) out->online = FC_OFFLINE;
    for (int i = 0; i < f.post_count; ++i) if (f.posts[i].file == FC_HERE) out->size += f.posts[i].bytes;
}
void fake_fc_link(enum fc_net net, enum fc_link link, enum fc_trouble trouble)
{
    struct fc_account *a = &f.account[net];
    *a = (struct fc_account){ .link = link, .trouble = trouble, .online = link == FC_IN ? FC_ONLINE : FC_OFFLINE, .loading = -1 };
    if (link == FC_IN) {
        copy(a->name, FC_NAME, "Robin");
        copy(a->number, FC_NUMBER, "07700 900811");
    }
    f.step_at[net] = 0;
    f.changed = true;
}
void fake_fc_all(enum fc_link link, enum fc_trouble trouble) { for (int i = 0; i < FC_NETS; ++i) fake_fc_link(i, link, trouble); }
void fake_fc_online(enum fc_online online) { for (int i = 0; i < FC_NETS; ++i) if (in(i)) f.account[i].online = online; f.changed = true; }
static void busy(enum fc_net net) { f.account[net].step = FC_BUSY; f.account[net].trouble = FC_FINE; f.step_at[net] = f.now + STEP_AFTER; }
void fc_join(enum fc_net net, const char *number)
{
    fake_fc_link(net, FC_JOINING, FC_FINE);
    copy(f.account[net].number, FC_NUMBER, number);
    busy(net);
    did("join %d %s", net, number);
}
// What comes after the last step: for Signal the puzzle, a code that reads itself, and
// for Telegram a code from another device and a password.
static void step(enum fc_net net)
{
    struct fc_account *a = &f.account[net];
    enum fc_step was = a->step;
    f.step_at[net] = 0;
    f.changed = true;
    if (was == FC_BUSY && !a->way && net == FC_SIGNAL && !*a->hint) { a->step = FC_HUMAN; return; }
    if (was == FC_BUSY && !a->way) {
        a->step = FC_CODE;
        a->digits = net == FC_SIGNAL ? 6 : 5;
        a->way = net == FC_SIGNAL ? FC_BY_TEXT : FC_BY_APP;
        a->other = net == FC_SIGNAL ? FC_BY_CALL : FC_BY_TEXT;
        *a->hint = 0;
        f.wait_from[net] = f.now;
        if (net == FC_SIGNAL) f.step_at[net] = f.now + CODE_AFTER;
    } else if (was == FC_BUSY && net == FC_TELEGRAM && !*a->name) {
        a->step = FC_PASSWORD;
        copy(a->hint, FC_HINT, "the first boat");
        copy(a->name, FC_NAME, "Robin");
    } else fake_fc_start(f.now);
}
void fc_answer(enum fc_net net, enum fc_step what, const char *said)
{
    struct fc_account *a = &f.account[net];
    did("answer %d %d %.40s", net, what, said);
    if (what == FC_CODE && !strcmp(said, "00000")) { a->trouble = FC_WRONG; return; }
    if (what == FC_HUMAN) copy(a->hint, FC_HINT, "solved");
    busy(net);
}
void fc_other_way(enum fc_net net) { f.account[net].trouble = FC_FINE; f.account[net].way = f.account[net].other; f.account[net].other = FC_NO_WAY; did("other %d", net); }
void fc_join_stop(enum fc_net net) { fake_fc_link(net, FC_OUT, FC_FINE); did("stop"); }
static void drop(int i);
void fc_sign_out(enum fc_net net)
{
    fake_fc_link(net, FC_OUT, FC_FINE);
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
    struct fc_chat *c = &r->c;
    char name[PHONE_NAME];
    if (*c->number && phone_name(c->number, name)) copy(c->name, FC_NAME, name);
    c->unread = 0;
    c->state = FC_RECEIVED;
    c->type = FC_WORDS;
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
        copy(c->last, FC_START, p->text);
        copy(c->who, FC_NAME, c->group ? p->from : "");
    }
    c->draft = *r->draft;
    if (c->draft) copy(c->last, FC_START, r->draft);
}
static int by_time(const void *a, const void *b)
{
    const struct fc_chat *x = a, *y = b;
    return x->pinned != y->pinned ? y->pinned - x->pinned : (x->when < y->when) - (x->when > y->when);
}
static int sorted(bool archived, const char *filter, struct fc_chat out[CHATS])
{
    int n = 0;
    for (int i = 0; i < f.room_count; ++i) {
        fill(&f.rooms[i]);
        struct fc_chat *c = &f.rooms[i].c;
        if (!in(c->net)) continue;
        if (!c->when || (filter && *filter ? !phone_matches(filter, c->name, c->number) : c->archived != archived)) continue;
        out[n++] = *c;
    }
    qsort(out, (size_t)n, sizeof *out, by_time);
    return n;
}
static struct fc_chat list[CHATS];
int fc_chat_count(bool archived, const char *filter) { return sorted(archived, filter, list); }
bool fc_chats(bool archived, const char *filter, int i, struct fc_chat *out)
{
    int n = sorted(archived, filter, list);
    if (i >= 0 && i < n) *out = list[i];
    return i >= 0 && i < n;
}
bool fc_chat(int64_t id, struct fc_chat *out)
{
    struct room *r = room(id);
    if (!r) return false;
    fill(r);
    *out = r->c;
    return true;
}
int fc_unread(void)
{
    int n = 0;
    for (int i = 0; i < f.room_count; ++i) {
        fill(&f.rooms[i]);
        n += f.rooms[i].c.unread && !f.rooms[i].c.muted && !f.rooms[i].c.archived;
    }
    return n;
}
void fc_open(int64_t chat)
{
    bool news = f.front != chat;
    f.front = (int)chat;
    for (int i = 0; i < f.post_count; ++i)
        if (f.posts[i].chat == chat && f.posts[i].unread) { f.posts[i].unread = false; news = true; }
    if (chat && room(chat)->c.mentioned) { room(chat)->c.mentioned = false; news = true; }
    if (news) did("open %d", (int)chat);
}
void fc_typing(int64_t chat) { copy(fake_fc_last, sizeof fake_fc_last, chat ? "typing" : ""); }
void fc_draft(int64_t chat, char out[FC_TEXT]) { copy(out, FC_TEXT, room(chat) ? room(chat)->draft : ""); }
void fc_draft_save(int64_t chat, const char *text)
{
    if (room(chat)) copy(room(chat)->draft, FC_TEXT, text);
    f.changed = true;
}
void fc_mark(int64_t chat, enum fc_mark mark, bool on)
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
void fc_clear(int64_t chat)
{
    for (int i = f.post_count - 1; i >= 0; --i) if (f.posts[i].chat == chat) drop(i);
    did("clear %d", (int)chat);
}
void fc_leave(int64_t chat) { room(chat)->c.closed = true; did("leave %d", (int)chat); }

static struct room *new_room(enum fc_net net, const char *name, const char *number, const char *about)
{
    if (f.room_count == CHATS) return NULL;
    struct room *r = &f.rooms[f.room_count++];
    *r = (struct room){ .c = { .id = f.room_count, .net = net, .group = !number, .callable = number } };
    copy(r->c.name, FC_NAME, name);
    copy(r->c.number, FC_NUMBER, number ? number : "");
    copy(r->about, sizeof r->about, about);
    return r;
}
static int64_t with(enum fc_net net, const char *number)
{
    for (int i = 0; i < f.room_count; ++i)
        if (f.rooms[i].c.net == net && *f.rooms[i].c.number && phone_same_number(f.rooms[i].c.number, number)) return i + 1;
    return 0;
}
// Everybody is on Signal, and some are on Telegram.
void fc_find(const char *number)
{
    f.search = FC_ASKING;
    f.found_at = f.now + 900;
    for (int i = 0; i < FC_NETS; ++i) {
        f.found[i] = in(i) ? with(i, number) : 0;
        if (!f.found[i] && in(i) && i == FC_SIGNAL && !phone_same_number(number, FAKE_FC_LOST)) f.found[i] = new_room(i, number, number, "")->c.id;
    }
    did("find %s", number);
}
enum fc_search fc_found(int64_t chat[FC_NETS])
{
    enum fc_search was = f.search;
    memcpy(chat, f.found, sizeof f.found);
    if (was != FC_ASKING) f.search = FC_IDLE;
    return was;
}
int64_t fc_twin(int64_t chat)
{
    struct room *r = room(chat);
    return r && *r->c.number && in(!r->c.net) ? with(!r->c.net, r->c.number) : 0;
}
static int people(const struct room *r) { int n = 0; while (n < PEOPLE && r->people[n]) ++n; return n; }
static void invite(struct room *r, const char *number)
{
    int n = people(r);
    if (n == PEOPLE) return;
    if (!phone_name(number, r->invited[n])) copy(r->invited[n], FC_NAME, number);
    r->people[n] = r->invited[n];
}
static struct post *store(int64_t chat, const char *from, enum fc_type type, const char *text, int64_t when);
void fc_group(enum fc_net net, const char *name, const char *const *numbers, int count)
{
    struct room *r = new_room(net, name, NULL, "");
    for (int i = 0; i < count; ++i) invite(r, numbers[i]);
    r->owner = true;
    store(r->c.id, "", FC_NEWS, "You made this group", wall_clock(f.now));
    memset(f.found, 0, sizeof f.found);
    f.found[net] = r->c.id;
    f.search = FC_ASKING;
    f.found_at = f.now + 900;
    did("group %d %s %d", net, name, count);
}
void fc_group_name(int64_t chat, const char *name) { copy(room(chat)->c.name, FC_NAME, name); did("name %s", name); }
void fc_group_add(int64_t chat, const char *number) { invite(room(chat), number); did("add %s", number); }
void fc_group_remove(int64_t chat, int64_t member)
{
    struct room *r = room(chat);
    memmove(r->people + member - 1, r->people + member, (size_t)(PEOPLE - member) * sizeof *r->people);
    r->people[PEOPLE - 1] = NULL;
    did("remove %d", (int)member);
}
bool fc_info(int64_t chat, struct fc_info *out)
{
    struct room *r = room(chat);
    if (!r) return false;
    *out = (struct fc_info){ .vanish = r->vanish, .blocked = r->blocked, .admin = r->owner, .may_add = r->owner, .may_name = r->owner,
                             .members = r->c.group ? people(r) + 1 : 0 };
    copy(out->about, sizeof out->about, r->about);
    if (!r->c.group && r->c.net == FC_SIGNAL) copy(out->safety, sizeof out->safety, "31415 92653 58979 32384 62643 38327 95028 84197 16939 93751 05820 97494");
    return true;
}
bool fc_members(int64_t chat, int i, struct fc_member *out)
{
    struct room *r = room(chat);
    struct fc_info info;
    if (!r || !fc_info(chat, &info) || i >= info.members) return false;
    *out = (struct fc_member){ .id = i + 1, .me = i == info.members - 1 };
    out->admin = r->owner ? out->me : !i;
    if (!out->me) {
        struct contact c;
        copy(out->name, FC_NAME, r->people[i]);
        for (int k = 0; phone_contacts("", k, &c, 1); ++k) if (!strcmp(c.name, out->name)) copy(out->number, FC_NUMBER, c.number);
    }
    return true;
}
void fc_vanish(int64_t chat, int seconds) { room(chat)->vanish = seconds; did("vanish %d %d", (int)chat, seconds); }

// --- messages ---

static struct post *at(int64_t chat, int back)
{
    for (int i = f.post_count - 1; i >= 0; --i)
        if (f.posts[i].chat == chat && !back--) return &f.posts[i];
    return NULL;
}
int fc_message_count(int64_t chat)
{
    int n = 0;
    for (int i = 0; i < f.post_count; ++i) n += f.posts[i].chat == chat;
    return n;
}
static void give(const struct post *p, struct fc_message *m)
{
    ++fake_fc_reads;
    *m = (struct fc_message){ .id = p->id, .when = p->when, .type = p->type, .state = p->state, .starred = p->starred,
        .edited = p->edited, .forwarded = p->forwarded, .heard = p->heard, .reacted = p->reacted,
        .seconds = p->seconds, .bytes = p->bytes, .file = p->file, .once = p->once, .video = p->video };
    copy(m->from, FC_NAME, p->from);
    copy(m->text, FC_TEXT, p->text);
    copy(m->reactions, FC_EMOJI, p->reactions);
    if (p->picture && !p->once) {
        m->width = p->picture == CAT ? 84 : p->picture == CAKE ? 95 : FC_SMALL_W;
        m->height = p->picture == CAT ? 84 : FC_SMALL_H;
    }
    const struct post *q = p->answers ? post(p->answers) : NULL;
    if (!q) return;
    copy(m->quote_from, FC_NAME, *q->from ? q->from : "You");
    copy(m->quote, FC_START, q->text);
    m->quote_type = q->type;
}
bool fc_message(int64_t chat, int back, struct fc_message *out)
{
    const struct post *p = at(chat, back);
    if (p) give(p, out);
    return p;
}
int fc_message_back(int64_t chat, int64_t id)
{
    int back = 0;
    for (int i = f.post_count - 1; i >= 0; --i) {
        if (f.posts[i].chat != chat) continue;
        if (f.posts[i].id == id) return back;
        ++back;
    }
    return -1;
}
static struct post *store(int64_t chat, const char *from, enum fc_type type, const char *text, int64_t when)
{
    if (f.post_count == POSTS) drop(0);
    struct post *p = &f.posts[f.post_count++];
    *p = (struct post){ .id = ++f.id, .chat = (int)chat, .type = type, .text = strdup(text), .when = when, .at = f.now,
                        .state = from ? FC_RECEIVED : FC_SENDING };
    copy(p->from, FC_NAME, from ? from : "");
    f.changed = true;
    return p;
}
static void tell(int kind, int64_t chat, const char *who, const char *text)
{
    if (f.event_count == EVENTS) memmove(f.events, f.events + 1, --f.event_count * sizeof *f.events);
    struct fc_event *e = &f.events[f.event_count++];
    *e = (struct fc_event){ .kind = kind, .chat = chat };
    fill(room(chat));
    copy(e->name, FC_NAME, room(chat)->c.name);
    copy(e->who, FC_NAME, who);
    copy(e->text, FC_START, text);
    f.changed = true;
}
void fake_fc_text(int chat, const char *from, const char *text)
{
    struct room *r = room(chat);
    fill(r);
    struct post *p = store(chat, from ? from : r->c.name, FC_WORDS, text, wall_clock(f.now));
    *r->c.typing = 0;
    p->unread = f.front != chat;
    if (r->c.muted || r->c.archived) return;
    tell(FC_ARRIVED, chat, r->c.group ? from : "", text);
}
static struct post *mine(int64_t chat, enum fc_type type, const char *text)
{
    struct post *p = store(chat, NULL, type, text, wall_clock(f.now));
    *room(chat)->draft = 0;
    f.reply_to = (int)chat;
    f.reply_at = f.now + REPLY_AFTER;
    return p;
}
void fc_send(int64_t chat, const char *text, int64_t answers)
{
    mine(chat, FC_WORDS, text)->answers = answers;
    did("send %d %.40s", (int)chat, text);
}
void fc_send_picked(int64_t chat, const char *caption, int64_t answers)
{
    struct post *p = mine(chat, f.shot_film ? FC_VIDEO : FC_PHOTO, caption);
    p->picture = f.shot;
    p->file = FC_HERE;
    p->seconds = f.shot_film ? 4 : 0;
    p->answers = answers;
    f.picked = FC_NOT_PICKED;
    did("photo %.40s", caption);
}
void fc_send_place(int64_t chat, double latitude, double longitude)
{
    mine(chat, FC_PLACE, "");
    did("place %.3f %.3f", latitude, longitude);
}
void fc_send_person(int64_t chat, const char *name, const char *number)
{
    mine(chat, FC_PERSON, name);
    did("person %.20s %s", name, number);
}
void fc_retry(int64_t message) { struct post *p = post(message); p->state = FC_SENDING; p->at = f.now; did("retry"); }
void fc_edit(int64_t message, const char *text)
{
    struct post *p = post(message);
    free(p->text);
    p->text = strdup(text);
    p->edited = true;
    did("edit %.40s", text);
}
void fc_delete(int64_t message, bool everyone)
{
    struct post *p = post(message);
    if (everyone) {
        p->type = FC_DELETED;
        p->text[0] = p->reactions[0] = 0;
        p->picture = NOTHING;
    } else drop((int)(p - f.posts));
    did("delete %d", everyone);
}
void fc_react(int64_t message, const char *emoji)
{
    struct post *p = post(message);
    p->reacted += !!*emoji - !!*p->reactions;
    copy(p->reactions, FC_EMOJI, emoji);
    did("react %s", emoji);
}
void fc_star(int64_t message, bool on) { post(message)->starred = on; did("star %d", on); }
void fc_forward(int64_t message, int64_t chat)
{
    struct post from = *post(message), *p = mine(chat, from.type, from.text);
    p->picture = from.picture;
    p->forwarded = true;
    did("forward %d", (int)chat);
}
int fc_starred_count(void)
{
    int n = 0;
    for (int i = 0; i < f.post_count; ++i) n += f.posts[i].starred;
    return n;
}
bool fc_starred(int i, int64_t *chat, struct fc_message *out)
{
    for (int k = f.post_count - 1; k >= 0; --k)
        if (f.posts[k].starred && !i--) { *chat = f.posts[k].chat; give(&f.posts[k], out); return true; }
    return false;
}
bool fc_poll(int64_t message, struct fc_poll *out)
{
    *out = f.poll;
    return post(message) && post(message)->type == FC_POLL;
}
void fc_vote(int64_t message, unsigned options)
{
    (void)message;
    for (int i = 0; i < f.poll.count; ++i) {
        bool on = options >> i & 1;
        f.poll.option[i].votes += on - f.poll.option[i].mine;
        f.poll.option[i].mine = on;
    }
    did("vote %x", options);
}
bool fc_place(int64_t message, double *latitude, double *longitude)
{
    *latitude = 51.5416;
    *longitude = -0.0251;
    return post(message) && post(message)->type == FC_PLACE;
}
bool fc_person(int64_t message, char name[FC_NAME], char number[FC_NUMBER])
{
    copy(name, FC_NAME, post(message) ? post(message)->text : "");
    copy(number, FC_NUMBER, "020 7946 0177");
    return post(message) && post(message)->type == FC_PERSON;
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
bool fc_small(int64_t message, uint16_t *rgb565, int room)
{
    const struct post *p = post(message);
    struct fc_message m;
    if (!p || !p->picture) return false;
    give(p, &m);
    if (m.width * m.height > room) return false;
    for (int y = 0; y < m.height; ++y) for (int x = 0; x < m.width; ++x) {
        bool clear;
        uint16_t c = pixel(p->picture, ((float)x + .5F)/(float)m.width, ((float)y + .5F)/(float)m.height, &clear);
        *rgb565++ = clear ? FC_CLEAR : c;
    }
    return true;
}
void fc_fetch(int64_t message)
{
    struct post *p = post(message);
    if (p->file != FC_NOT_HERE) return;
    p->file = FC_COMING;
    p->at = f.now;
    did("fetch");
}
void fc_show(const struct fc_view *view) { f.view = *view; f.changed = true; }
const uint16_t *fc_shown(int *width, int *height)
{
    static uint16_t *full;
    static struct fc_view drawn;
    struct post choice = { .picture = f.view.message == FC_PICK ? f.shot : LAKE, .file = FC_HERE };
    const struct post *p = f.view.message < 0 ? &choice : post(f.view.message);
    if (!p || !p->picture || p->file != FC_HERE) return NULL;
    float ratio = p->picture == CAT ? 1 : p->picture == CAKE ? .75F : f.view.message == FC_FINDER || (f.view.message == FC_PICK && from_camera) ? .92F : 4/3.F;
    if (f.view.turned) ratio = 1/ratio;
    float tall = (float)f.view.width / ratio;
    if (tall > (float)f.view.height) tall = (float)f.view.height;
    int h = (int)(tall*(float)f.view.zoom), w = (int)(tall*ratio*(float)f.view.zoom + .5F), all_w = w, all_h = h;
    if (w > f.view.width) w = f.view.width;
    if (h > f.view.height) h = f.view.height;
    *width = w;
    *height = h;
    struct fc_audio a;
    fc_audio(&a);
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
unsigned fc_small_turn(void) { return 0; }
bool fc_file(int64_t message, char path[FC_PATH])
{
    const struct post *p = post(message);
    snprintf(path, FC_PATH, "/tmp/%s", p && p->type == FC_FILE ? p->text : "FlipChat 1.jpg");
    did("file");
    return p && p->file == FC_HERE;
}
bool fc_pick(const char *path)
{
    did("pick %.40s", path);
    f.picked = FC_PICKED;
    from_camera = false;
    f.shot = LAKE;
    f.shot_film = false;
    return true;
}
enum fc_picked fc_picked(bool *film) { *film = f.shot_film; return f.picked; }
void fc_camera(struct fc_camera *out) { *out = f.camera; if (out->filming) out->ms = (int)(f.now - f.film_at); }
void fc_camera_open(void) { f.camera = (struct fc_camera){ .there = true }; f.picked = FC_NOT_PICKED; did("camera"); }
void fc_camera_close(void) { f.camera = (struct fc_camera){0}; did("no camera"); }
void fc_camera_snap(void) { fc_pick("camera"); from_camera = true; f.camera.there = false; did("snap"); }
void fc_camera_film(bool on)
{
    f.camera.filming = on;
    f.film_at = f.now;
    if (!on) {
        fc_pick("camera");
        f.shot = ROLL;
        f.shot_film = true;
        f.camera.there = false;
    }
    did("film %d", on);
}
static const enum picture gifs[] = { ROLL, CAT, LAKE, FACE, CAKE, BALL };
enum fc_search fc_gifs(int *count) { *count = f.gifs == FC_FOUND ? COUNT(gifs) : 0; return f.gifs; }
void fc_gifs_find(const char *words) { f.gifs = FC_ASKING; f.gifs_at = f.now + 900; did("gifs %.40s", words); }
bool fc_gif(int i, int64_t now, uint16_t rgb565[FC_GIF_W * FC_GIF_H])
{
    float was = moment;
    moment = (float)(now % 2000)/2000;
    for (int y = 0; y < FC_GIF_H; ++y) for (int x = 0; x < FC_GIF_W; ++x) {
        bool clear;
        uint16_t c = pixel(gifs[i], ((float)x + .5F)/FC_GIF_W, ((float)y + .5F)/FC_GIF_H, &clear);
        *rgb565++ = clear ? 0xffff : c;
    }
    moment = was;
    return true;
}
void fc_send_gif(int64_t chat, int i, int64_t answers)
{
    struct post *p = mine(chat, FC_GIF, "");
    p->picture = gifs[i];
    p->file = FC_HERE;
    p->answers = answers;
    p->seconds = 2;
    did("gif %d", i);
}

// --- calls ---

bool fc_call(struct fc_call *out) { *out = f.call; return f.call.state != FC_NO_CALL; }
static void begin(int64_t chat, enum fc_call_state state, bool video)
{
    struct room *r = room(chat);
    fill(r);
    f.call = (struct fc_call){ .id = ++f.calls, .chat = chat, .net = r->c.net, .state = state, .video = video, .camera = video && state == FC_CALLING,
                                 .route = video ? ROUTE_SPEAKER : ROUTE_EARPIECE };
    copy(f.call.name, FC_NAME, r->c.name);
    copy(f.call.number, FC_NUMBER, r->c.number);
    f.call_at = f.now;
    f.changed = true;
}
static void over(enum fc_call_end end, bool own)
{
    struct post *p = store(f.call.chat, own ? NULL : f.call.name, FC_CALL, "", wall_clock(f.now));
    p->seconds = f.call.since ? (int)((f.now - f.call.since + 999)/1000) : 0;
    p->video = f.call.video;
    p->at = 0;
    if (own) p->state = FC_READ;
    f.call.state = FC_OVER;
    f.call.end = end;
    f.call_at = f.now;
    f.changed = true;
}
static bool dialled;
void fake_fc_ring(int chat, bool video) { begin(chat, FC_RINGS, video); dialled = false; }
void fake_fc_gone(void) { bool missed = !f.call.since; int64_t chat = f.call.chat; over(FC_UNANSWERED, false); if (missed) tell(FC_MISSED, chat, "", ""); }
void fc_dial(int64_t chat, bool video) { begin(chat, FC_CALLING, video); dialled = true; did("dial %d %d", (int)chat, video); }
void fc_pick_up(bool camera) { f.call.state = FC_JOINS; f.call.camera = camera; f.call_at = f.now; did("pick up %d", camera); }
void fc_hang_up(void) { if (f.call.state && f.call.state != FC_OVER) over(FC_HUNG_UP, dialled); did("hang up"); }
void fc_speaker(bool on) { f.call.route = on ? ROUTE_SPEAKER : ROUTE_EARPIECE; did("speaker %d", on); }
void fc_mute(bool on) { f.call.muted = on; did("mute %d", on); }
void fc_call_camera(bool on) { f.call.camera = on; f.call.video |= on; did("own camera %d", on); }
const uint16_t *fc_call_view(bool own, int *width, int *height)
{
    static uint16_t large[240 * 320], small[FC_OWN_W * FC_OWN_H];
    int w = *width = own ? FC_OWN_W : 240, h = *height = own ? FC_OWN_H : 320;
    if (own ? !f.call.camera : f.call.state != FC_TALKS || !f.call.their_camera) return NULL;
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
    enum fc_call_state was = f.call.state;
    if (was == FC_CALLING && age >= RING_MS) f.call.state = FC_RINGS_THERE;
    else if ((was == FC_RINGS_THERE && age >= ANSWER_MS) || (was == FC_JOINS && age >= RING_MS)) {
        f.call.state = FC_TALKS;
        f.call.since = f.now;
        f.call.their_camera = f.call.video;
    } else if (was == FC_OVER && age >= OVER_MS) f.call.state = FC_NO_CALL;
    f.changed |= was != f.call.state || (was == FC_TALKS && f.call.their_camera);
}

// --- sounds ---

static int heard(void) { return f.audio.ms + (f.audio.paused || f.audio.recorded ? 0 : (int)(f.now - f.sound_at)); }
void fc_audio(struct fc_audio *out)
{
    *out = f.audio;
    if (out->message || out->recording) out->ms = heard();
    if (out->recording) out->level = 30 + (int)(out->ms/7 % 53);
}
void fc_play(int64_t message)
{
    struct post *p = post(message);
    if (f.audio.message != message || !message) f.audio = (struct fc_audio){ .message = message, .length = p ? p->seconds*1000 : 4000 };
    else {
        f.audio.ms = heard();
        f.audio.paused = !f.audio.paused;
    }
    f.sound_at = f.now;
    if (p) p->heard = true;
    did("play");
}
void fc_play_from(int ms)
{
    f.audio.ms = ms < 0 ? 0 : ms > f.audio.length ? f.audio.length : ms;
    f.sound_at = f.now;
    did("from %d", f.audio.ms);
}
void fc_play_stop(void) { f.audio = (struct fc_audio){0}; did("quiet"); }
void fc_record(void) { f.audio = (struct fc_audio){ .recording = true }; f.sound_at = f.now; did("record"); }
void fc_record_stop(void)
{
    f.audio = (struct fc_audio){ .recorded = true, .length = heard(), .ms = heard() };
    did("recorded");
}
void fc_record_drop(void) { f.audio = (struct fc_audio){0}; did("drop"); }
void fc_record_send(int64_t chat)
{
    struct post *p = mine(chat, FC_VOICE, "");
    p->seconds = (heard() + 500)/1000;
    p->file = FC_HERE;
    f.audio = (struct fc_audio){0};
    did("voice %d", p->seconds);
}

// --- choices ---

int fc_choice(enum fc_choice choice) { return f.choices[choice]; }
void fc_choose(enum fc_choice choice, int value) { f.choices[choice] = value; did("choose %d %d", choice, value); }
void fc_tidy(void)
{
    for (int i = 0; i < f.post_count; ++i) if (f.posts[i].file == FC_HERE) f.posts[i].file = FC_NOT_HERE;
    did("tidy");
}
bool fc_event(struct fc_event *out)
{
    if (!f.event_count) return false;
    *out = f.events[0];
    memmove(f.events, f.events + 1, --f.event_count * sizeof *f.events);
    return true;
}

// --- time ---

static bool due(int64_t at) { return at && f.now >= at; }
bool fc_update(int64_t now)
{
    f.now = now;
    if (!f.on) return false;
    for (int i = 0; i < FC_NETS; ++i) if (due(f.step_at[i])) step(i);
    if (f.call.state) call_goes_on();
    f.changed |= f.camera.there;
    if (due(f.gifs_at)) { f.gifs = FC_FOUND; f.gifs_at = 0; f.changed = true; }
    if (due(f.found_at)) {
        f.search = f.found[0] || f.found[1] ? FC_FOUND : FC_NOT_THERE;
        f.found_at = 0;
        f.changed = true;
    }
    for (int i = 0; i < f.post_count; ++i) {
        struct post *p = &f.posts[i];
        int64_t age = now - p->at;
        enum fc_state state = p->state;
        if (p->file == FC_COMING && age >= FETCH_MS) { p->file = FC_HERE; f.changed = true; }
        if (!p->at || p->state == FC_RECEIVED || p->state == FC_FAILED || f.account[room(p->chat)->c.net].online != FC_ONLINE) continue;
        if (state == FC_SENDING && age >= SENT_AFTER) state = FC_SENT;
        if (state == FC_SENT && age >= DELIVERED_AFTER) state = FC_DELIVERED;
        if (state == FC_DELIVERED && age >= READ_AFTER) state = FC_READ;
        if (state != p->state) { p->state = state; f.changed = true; }
    }
    if (f.reply_at && now >= f.reply_at - REPLY_AFTER + TYPING_AFTER && room(f.reply_to) && f.account[room(f.reply_to)->c.net].online == FC_ONLINE) {
        struct room *r = room(f.reply_to);
        if (!*r->c.typing) {
            fill(r);
            copy(r->c.typing, FC_NAME, *r->people ? r->people[0] : r->c.name);
            f.changed = true;
        }
        if (now >= f.reply_at) {
            f.reply_at = 0;
            fake_fc_text(f.reply_to, *r->people ? r->people[0] : NULL, "Sounds good 👍");
        }
    }
    if (f.audio.message && !f.audio.paused && heard() >= f.audio.length) fc_play_stop();
    bool changed = f.changed || (f.audio.message && !f.audio.paused) || f.audio.recording;
    f.changed = false;
    return changed;
}
int fc_wait(struct pollfd *peer, int timeout, int64_t now)
{
    (void)now;
    peer->fd = -1;
    if (!f.on) return timeout;
    bool lively = f.reply_at || f.found_at || f.step_at[0] || f.step_at[1] || f.audio.message || f.audio.recording || f.call.state || f.camera.there || f.gifs_at;
    for (int i = 0; i < f.post_count; ++i)
        lively |= f.posts[i].file == FC_COMING || (f.posts[i].at && f.posts[i].state > FC_RECEIVED && f.posts[i].state < FC_READ);
    return lively && (timeout < 0 || timeout > 200) ? 200 : timeout;
}
void fc_start(void) {}
void fc_front(bool shown, bool lit, bool wifi) { (void)shown, (void)lit, (void)wifi; }
bool fc_awake(int64_t *look_at) { *look_at = 0; return false; }
void fc_close(void) {}

void fake_fc_word(const char *word)
{
    static const struct { const char *word; enum fc_step step; } steps[] = {
        { "human", FC_HUMAN }, { "code", FC_CODE }, { "pin", FC_LOCK_PIN }, { "password", FC_PASSWORD }, { "name", FC_FIRST_NAME }
    };
    for (int i = 0; i < COUNT(steps); ++i) if (!strcmp(word, steps[i].word)) {
        enum fc_net net = steps[i].step == FC_PASSWORD ? FC_TELEGRAM : FC_SIGNAL;
        fake_fc_link(net, FC_JOINING, FC_FINE);
        f.account[net].step = steps[i].step;
        f.account[net].way = FC_BY_TEXT;
        f.account[net].other = FC_BY_CALL;
        f.wait_from[net] = f.now;
        copy(f.account[net].number, FC_NUMBER, "07700 900811");
    }
    if (!strcmp(word, "out")) fake_fc_all(FC_OUT, FC_FINE);
    else if (!strcmp(word, "absent")) fake_fc_all(FC_ABSENT, FC_FINE);
    else if (!strcmp(word, "offline")) fake_fc_online(FC_OFFLINE);
    else if (!strcmp(word, "connecting")) fake_fc_online(FC_CONNECTING);
    else if (!strcmp(word, "online")) fake_fc_online(FC_ONLINE);
    else if (!strcmp(word, "ring")) fake_fc_ring(FAKE_FC_SAM, false);
    else if (!strcmp(word, "video")) fake_fc_ring(FAKE_FC_ALEX, true);
    else if (!strcmp(word, "gone")) fake_fc_gone();
    else if (!strcmp(word, "text")) fake_fc_text(FAKE_FC_ALEX, NULL, "Kettle is on ☕");
}

// --- the samples ---

static struct post *said(int chat, const char *from, int64_t ago, enum fc_type type, const char *text)
{
    struct post *p = store(chat, from, type, text, wall_clock(f.now) - ago);
    p->at = 0;
    if (!from) p->state = FC_READ;
    return p;
}

void fake_fc_start(int64_t now)
{
    f.now = now;
    while (f.post_count) free(f.posts[--f.post_count].text);
    f.room_count = f.event_count = 0;
    f.search = FC_IDLE;
    f.reply_at = f.found_at = 0;
    f.audio = (struct fc_audio){0};
    f.on = true;
    f.call.state = FC_NO_CALL;
    f.camera = (struct fc_camera){0};
    f.gifs = FC_IDLE;
    f.gifs_at = 0;
    fake_fc_all(FC_IN, FC_FINE);
    f.choices[FC_STAY] = f.choices[FC_RECEIPTS] = f.choices[FC_LOAD] = f.choices[FC_GROUPS] = 1;
    static const char *const names[][2] = { { "Mum", "020 7946 0112" }, { "Sunday football", NULL }, { "Alex Morgan", "07700 900142" },
        { "Flat 4B", NULL }, { "Jamie Chen", "07700 900317" }, { "Riley Park", "07700 900468" }, { "Sam Okafor", "07700 900555" },
        { "Élodie Martin", "07700 900623" }, { "Book club", NULL } };
    static const char *const abouts[] = { "Gone to the garden", "Every Sunday at ten, at the park. Bring both shirts.",
        "Available", "Bins: Tuesday. Rent: the first.", "At work", "", "Hello!", "🌊", "One book a month" };
    static const enum fc_net nets[] = { FC_SIGNAL, FC_TELEGRAM, FC_SIGNAL, FC_SIGNAL, FC_TELEGRAM, FC_SIGNAL, FC_TELEGRAM, FC_SIGNAL, FC_TELEGRAM };
    static const char *const people_of[][PEOPLE] = { [FAKE_FC_FOOTBALL] = { "Alex Morgan", "Riley Park", "Jamie Chen", "Sam Okafor", "Tariq" },
        [FAKE_FC_FLAT] = { "Jamie Chen", "Élodie Martin" }, [FAKE_FC_BOOKS] = { "Élodie Martin", "Nora", "Mum" } };
    for (int i = 0; i < COUNT(names); ++i) new_room(nets[i], names[i][0], names[i][1], abouts[i]);
    for (int i = 1; i < COUNT(people_of); ++i) memcpy(room(i)->people, people_of[i], sizeof people_of[i]);
    room(FAKE_FC_MUM)->c.pinned = true;
    room(FAKE_FC_FOOTBALL)->c.mentioned = true;
    room(FAKE_FC_BOOKS)->c.archived = room(FAKE_FC_BOOKS)->c.muted = true;
    f.poll = (struct fc_poll){ .count = 3, .option = { { "Curry", 2, false }, { "Pizza", 1, true }, { "Something green", 0, false } } };
    struct post *p;
    said(FAKE_FC_BOOKS, "Nora", 9*(int64_t)DAY, FC_WORDS, "Next one is at mine.");
    said(FAKE_FC_ELODIE, "Élodie Martin", 5*DAY, FC_WORDS, "Did you find the tickets?");
    copy(room(FAKE_FC_ELODIE)->draft, FC_TEXT, "Yes! They were in");
    said(FAKE_FC_SAM, NULL, 3*DAY + 2*HOUR, FC_WORDS, "I'll ring you tomorrow");
    said(FAKE_FC_SAM, "Sam Okafor", 2*DAY + 3*HOUR, FC_CALL, "");
    said(FAKE_FC_RILEY, "Riley Park", DAY + 5*HOUR, FC_WORDS, "How was the dentist?");
    p = said(FAKE_FC_RILEY, "Riley Park", DAY + 4*HOUR, FC_VOICE, "");
    p->seconds = 42; p->file = FC_HERE; p->bytes = 84000;
    said(FAKE_FC_JAMIE, "Jamie Chen", 9*HOUR, FC_WORDS, "Can you get milk on the way home? And maybe some bread, if they still have the good one.");
    said(FAKE_FC_JAMIE, NULL, 8*HOUR + 50*MIN, FC_WORDS, "Got both 🥛");
    said(FAKE_FC_FLAT, "", 7*DAY, FC_NEWS, "Jamie Chen added you");
    said(FAKE_FC_FLAT, "Élodie Martin", 8*HOUR, FC_WORDS, "Friday dinner at ours?");
    said(FAKE_FC_FLAT, "Jamie Chen", 7*HOUR + 40*MIN, FC_POLL, "What shall we cook on Friday?");
    said(FAKE_FC_FLAT, NULL, 7*HOUR, FC_WORDS, "I'll bring the drinks");
    p = said(FAKE_FC_ALEX, "Alex Morgan", DAY + 2*HOUR, FC_FILE, "Cabin booking.pdf");
    p->bytes = 214000;
    said(FAKE_FC_ALEX, NULL, DAY + HOUR, FC_WORDS, "Booked! Two nights, and the boat is included.")->starred = true;
    p = said(FAKE_FC_ALEX, "Alex Morgan", 64*MIN, FC_PHOTO, "Look at this place!");
    p->picture = LAKE; p->file = FC_HERE; p->bytes = 180000; copy(p->reactions, FC_EMOJI, "😍"); p->reacted = 1;
    p = said(FAKE_FC_ALEX, NULL, 58*MIN, FC_WORDS, "Wow 😍 is that the view from the cabin?");
    p->answers = p->id - 1;
    p = said(FAKE_FC_ALEX, "Alex Morgan", 52*MIN, FC_VOICE, "");
    p->seconds = 12; p->file = FC_HERE; p->bytes = 24000;
    said(FAKE_FC_ALEX, "Alex Morgan", 51*MIN, FC_PLACE, "Lakeside cabin");
    said(FAKE_FC_ALEX, NULL, 12*MIN, FC_WORDS, "On my way, there by six 🚗");
    p = said(FAKE_FC_FOOTBALL, "Tariq", 3*HOUR, FC_PHOTO, "New match ball!");
    p->picture = BALL; p->file = FC_HERE; p->bytes = 150000; copy(p->reactions, FC_EMOJI, "🔥👏"); p->reacted = 4;
    said(FAKE_FC_FOOTBALL, NULL, 2*HOUR, FC_WORDS, "Beautiful ⚽");
    p = said(FAKE_FC_FOOTBALL, "Jamie Chen", 2*HOUR - 5*MIN, FC_VIDEO, "It rolls!");
    p->picture = ROLL; p->file = FC_HERE; p->bytes = 1900000; p->seconds = 18;
    said(FAKE_FC_FOOTBALL, "Riley Park", 9*MIN, FC_WORDS, "Ten or half past?")->unread = true;
    said(FAKE_FC_FOOTBALL, "Sam Okafor", 7*MIN, FC_WORDS, "Ten. I have to leave at twelve.")->unread = true;
    p = said(FAKE_FC_FOOTBALL, "Alex Morgan", 4*MIN, FC_WORDS, "@Robin can you bring the pump?");
    p->unread = true;
    said(FAKE_FC_MUM, NULL, 30*HOUR, FC_WORDS, "Happy birthday Mum! 🎂🎉");
    p = said(FAKE_FC_MUM, "Mum", 29*HOUR, FC_PHOTO, "Thank you love ❤️ It was delicious");
    p->picture = CAKE; p->bytes = 210000;
    p = said(FAKE_FC_MUM, "Mum", 28*HOUR, FC_STICKER, "");
    p->picture = CAT; p->file = FC_HERE; p->bytes = 30000;
    said(FAKE_FC_MUM, NULL, 27*HOUR, FC_WORDS, "See you on Sunday");
}
