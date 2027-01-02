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
       TYPING_AFTER = 3600, CODE_AFTER = 1200, LINKED_AFTER = 9000, FETCH_MS = 1500 };
enum { MIN = 60000, HOUR = 60*MIN, DAY = 24*HOUR };
enum picture { NOTHING, LAKE, BALL, CAKE, CAT, ROLL };

struct post {
    int64_t id, when, at;
    int chat;
    enum wa_type type;
    enum wa_state state;
    enum wa_file file;
    enum picture picture;
    bool starred, edited, forwarded, heard, unread;
    int seconds, reacted;
    int64_t bytes, answers;
    char from[WA_NAME], reactions[WA_EMOJI], *text;
};
struct room {
    struct wa_chat c;
    const char *const *people;
    char draft[WA_TEXT], about[120];
    bool blocked;
    int vanish;
};
static const char *const football[] = { "Alex Morgan", "Riley Park", "Jamie Chen", "Sam Okafor", "Tariq", NULL };
static const char *const flat[] = { "Jamie Chen", "Élodie Martin", NULL };
static const char *const books[] = { "Élodie Martin", "Nora", "Mum", NULL };

static struct {
    bool on, changed;
    struct wa_status status;
    struct room rooms[CHATS];
    struct post posts[POSTS]; // Oldest first
    struct wa_event events[EVENTS];
    struct wa_poll poll;
    struct wa_audio audio;
    struct wa_view view;
    enum wa_search search;
    int64_t id, now, linked_at, found_at, reply_at, sound_at;
    int room_count, post_count, event_count, front, reply_to, found, choices[WA_CHOICES];
} f = { .status = { .loading = -1 } };
int fake_wa_reads;
char fake_wa_last[64];

__attribute__((format(printf, 1, 2))) static void did(const char *form, ...)
{
    va_list list;
    va_start(list, form);
    vsnprintf(fake_wa_last, sizeof fake_wa_last, form, list);
    va_end(list);
    f.changed = true;
}
static void copy(char *out, int size, const char *in) { snprintf(out, (size_t)size, "%s", in); }

// --- the link ---

void wa_status(struct wa_status *out)
{
    *out = f.status;
    out->size = 0;
    for (int i = 0; i < f.post_count; ++i) if (f.posts[i].file == WA_HERE) out->size += f.posts[i].bytes;
}
void fake_wa_link(enum wa_link link, enum wa_trouble trouble)
{
    f.status.link = link;
    f.status.trouble = trouble;
    f.status.online = link == WA_LINKED ? WA_ONLINE : WA_OFFLINE;
    *f.status.code = *f.status.typed = 0;
    f.linked_at = 0;
    f.changed = true;
}
void fake_wa_online(enum wa_online online) { f.status.online = online; f.changed = true; }
void wa_link(const char *number)
{
    fake_wa_link(WA_LINKING, WA_FINE);
    f.linked_at = f.now + CODE_AFTER + LINKED_AFTER;
    copy(f.status.number, WA_NUMBER, number ? number : "");
    did("link %s", number ? number : "");
}
void wa_link_stop(void) { fake_wa_link(WA_UNLINKED, WA_FINE); did("stop"); }
void wa_unlink(void)
{
    fake_wa_link(WA_UNLINKED, WA_FINE);
    while (f.post_count) free(f.posts[--f.post_count].text);
    f.room_count = 0;
    did("unlink");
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
    struct wa_chat *c = &r->c;
    char name[PHONE_NAME];
    if (*c->number && phone_name(c->number, name)) copy(c->name, WA_NAME, name);
    c->unread = 0;
    c->state = WA_RECEIVED;
    c->type = WA_WORDS;
    *c->last = *c->who = 0;
    for (int i = 0; i < f.post_count; ++i) {
        struct post *p = &f.posts[i];
        if (p->chat != c->id) continue;
        c->unread += p->unread;
        c->when = p->when;
        c->type = p->type;
        c->state = p->state;
        copy(c->last, WA_START, p->text);
        copy(c->who, WA_NAME, c->group ? p->from : "");
    }
    c->draft = *r->draft;
    if (c->draft) copy(c->last, WA_START, r->draft);
}
static int by_time(const void *a, const void *b)
{
    const struct wa_chat *x = a, *y = b;
    return x->pinned != y->pinned ? y->pinned - x->pinned : (x->when < y->when) - (x->when > y->when);
}
static int sorted(bool archived, const char *filter, struct wa_chat out[CHATS])
{
    int n = 0;
    for (int i = 0; i < f.room_count; ++i) {
        fill(&f.rooms[i]);
        struct wa_chat *c = &f.rooms[i].c;
        if (!c->when || (filter && *filter ? !phone_matches(filter, c->name, c->number) : c->archived != archived)) continue;
        out[n++] = *c;
    }
    qsort(out, (size_t)n, sizeof *out, by_time);
    return n;
}
static struct wa_chat list[CHATS];
int wa_chat_count(bool archived, const char *filter) { return sorted(archived, filter, list); }
bool wa_chats(bool archived, const char *filter, int i, struct wa_chat *out)
{
    int n = sorted(archived, filter, list);
    if (i >= 0 && i < n) *out = list[i];
    return i >= 0 && i < n;
}
bool wa_chat(int64_t id, struct wa_chat *out)
{
    struct room *r = room(id);
    if (!r) return false;
    fill(r);
    *out = r->c;
    return true;
}
int wa_unread(void)
{
    int n = 0;
    for (int i = 0; i < f.room_count; ++i) {
        fill(&f.rooms[i]);
        n += f.rooms[i].c.unread && !f.rooms[i].c.muted && !f.rooms[i].c.archived;
    }
    return n;
}
void wa_open(int64_t chat)
{
    bool news = f.front != chat;
    f.front = (int)chat;
    for (int i = 0; i < f.post_count; ++i)
        if (f.posts[i].chat == chat && f.posts[i].unread) { f.posts[i].unread = false; news = true; }
    if (chat && room(chat)->c.mentioned) { room(chat)->c.mentioned = false; news = true; }
    if (news) did("open %d", (int)chat);
}
void wa_typing(int64_t chat) { copy(fake_wa_last, sizeof fake_wa_last, chat ? "typing" : ""); }
void wa_draft(int64_t chat, char out[WA_TEXT]) { copy(out, WA_TEXT, room(chat) ? room(chat)->draft : ""); }
void wa_draft_save(int64_t chat, const char *text)
{
    if (room(chat)) copy(room(chat)->draft, WA_TEXT, text);
    f.changed = true;
}
void wa_mark(int64_t chat, enum wa_mark mark, bool on)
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
void wa_clear(int64_t chat)
{
    for (int i = f.post_count - 1; i >= 0; --i) if (f.posts[i].chat == chat) drop(i);
    did("clear %d", (int)chat);
}
void wa_leave(int64_t chat) { room(chat)->c.closed = true; did("leave %d", (int)chat); }

static struct room *new_room(const char *name, const char *number, const char *about)
{
    if (f.room_count == CHATS) return NULL;
    struct room *r = &f.rooms[f.room_count++];
    *r = (struct room){ .c = { .id = f.room_count, .group = !number } };
    copy(r->c.name, WA_NAME, name);
    copy(r->c.number, WA_NUMBER, number ? number : "");
    copy(r->about, sizeof r->about, about);
    return r;
}
void wa_find(const char *number)
{
    f.search = WA_ASKING;
    f.found_at = f.now + 900;
    f.found = 0;
    for (int i = 0; i < f.room_count; ++i)
        if (*f.rooms[i].c.number && phone_same_number(f.rooms[i].c.number, number)) f.found = i + 1;
    if (!f.found && !phone_same_number(number, FAKE_WA_LOST)) f.found = (int)new_room(number, number, "")->c.id;
    did("find %s", number);
}
enum wa_search wa_found(int64_t *chat)
{
    enum wa_search was = f.search;
    *chat = f.found;
    if (was != WA_ASKING) f.search = WA_IDLE;
    return was;
}
bool wa_info(int64_t chat, struct wa_info *out)
{
    struct room *r = room(chat);
    if (!r) return false;
    *out = (struct wa_info){ .vanish = r->vanish, .blocked = r->blocked };
    copy(out->about, sizeof out->about, r->about);
    for (const char *const *p = r->people; p && *p; ++p) ++out->members;
    if (r->c.group) ++out->members;
    return true;
}
bool wa_members(int64_t chat, int i, struct wa_member *out)
{
    struct room *r = room(chat);
    struct wa_info info;
    if (!r || !wa_info(chat, &info) || i >= info.members) return false;
    *out = (struct wa_member){ .admin = !i, .me = i == info.members - 1 };
    if (!out->me) {
        struct contact c;
        copy(out->name, WA_NAME, r->people[i]);
        for (int k = 0; phone_contacts("", k, &c, 1); ++k) if (!strcmp(c.name, out->name)) copy(out->number, WA_NUMBER, c.number);
    }
    return true;
}
void wa_vanish(int64_t chat, int seconds) { room(chat)->vanish = seconds; did("vanish %d %d", (int)chat, seconds); }

// --- messages ---

static struct post *at(int64_t chat, int back)
{
    for (int i = f.post_count - 1; i >= 0; --i)
        if (f.posts[i].chat == chat && !back--) return &f.posts[i];
    return NULL;
}
int wa_message_count(int64_t chat)
{
    int n = 0;
    for (int i = 0; i < f.post_count; ++i) n += f.posts[i].chat == chat;
    return n;
}
static void give(const struct post *p, struct wa_message *m)
{
    ++fake_wa_reads;
    *m = (struct wa_message){ .id = p->id, .when = p->when, .type = p->type, .state = p->state, .starred = p->starred,
        .edited = p->edited, .forwarded = p->forwarded, .heard = p->heard, .reacted = p->reacted,
        .seconds = p->seconds, .bytes = p->bytes, .file = p->file };
    copy(m->from, WA_NAME, p->from);
    copy(m->text, WA_TEXT, p->text);
    copy(m->reactions, WA_EMOJI, p->reactions);
    if (p->picture) {
        m->width = p->picture == CAT ? 84 : p->picture == CAKE ? 95 : WA_SMALL_W;
        m->height = p->picture == CAT ? 84 : WA_SMALL_H;
    }
    const struct post *q = p->answers ? post(p->answers) : NULL;
    if (!q) return;
    copy(m->quote_from, WA_NAME, *q->from ? q->from : "You");
    copy(m->quote, WA_START, q->text);
    m->quote_type = q->type;
}
bool wa_message(int64_t chat, int back, struct wa_message *out)
{
    const struct post *p = at(chat, back);
    if (p) give(p, out);
    return p;
}
int wa_message_back(int64_t chat, int64_t id)
{
    int back = 0;
    for (int i = f.post_count - 1; i >= 0; --i) {
        if (f.posts[i].chat != chat) continue;
        if (f.posts[i].id == id) return back;
        ++back;
    }
    return -1;
}
static struct post *store(int64_t chat, const char *from, enum wa_type type, const char *text, int64_t when)
{
    if (f.post_count == POSTS) drop(0);
    struct post *p = &f.posts[f.post_count++];
    *p = (struct post){ .id = ++f.id, .chat = (int)chat, .type = type, .text = strdup(text), .when = when, .at = f.now,
                        .state = from ? WA_RECEIVED : WA_SENDING };
    copy(p->from, WA_NAME, from ? from : "");
    f.changed = true;
    return p;
}
static void tell(int kind, int64_t chat, const char *who, const char *text)
{
    if (f.event_count == EVENTS) memmove(f.events, f.events + 1, --f.event_count * sizeof *f.events);
    struct wa_event *e = &f.events[f.event_count++];
    *e = (struct wa_event){ .kind = kind, .chat = chat };
    fill(room(chat));
    copy(e->name, WA_NAME, room(chat)->c.name);
    copy(e->who, WA_NAME, who);
    copy(e->text, WA_START, text);
    f.changed = true;
}
void fake_wa_text(int chat, const char *from, const char *text)
{
    struct room *r = room(chat);
    fill(r);
    struct post *p = store(chat, from ? from : r->c.name, WA_WORDS, text, wall_clock(f.now));
    *r->c.typing = 0;
    p->unread = f.front != chat;
    if (r->c.muted || r->c.archived) return;
    tell(WA_ARRIVED, chat, r->c.group ? from : "", text);
}
void fake_wa_ring(int chat)
{
    store(chat, room(chat)->c.name, WA_CALL, "", wall_clock(f.now));
    tell(WA_RINGS, chat, "", "");
}
static struct post *mine(int64_t chat, enum wa_type type, const char *text)
{
    struct post *p = store(chat, NULL, type, text, wall_clock(f.now));
    *room(chat)->draft = 0;
    f.reply_to = (int)chat;
    f.reply_at = f.now + REPLY_AFTER;
    return p;
}
void wa_send(int64_t chat, const char *text, int64_t answers)
{
    mine(chat, WA_WORDS, text)->answers = answers;
    did("send %d %.40s", (int)chat, text);
}
void wa_send_photo(int64_t chat, const char *caption)
{
    struct post *p = mine(chat, WA_PHOTO, caption);
    p->picture = LAKE;
    p->file = WA_HERE;
    did("photo %.40s", caption);
}
void wa_send_place(int64_t chat, double latitude, double longitude)
{
    mine(chat, WA_PLACE, "");
    did("place %.3f %.3f", latitude, longitude);
}
void wa_send_person(int64_t chat, const char *name, const char *number)
{
    mine(chat, WA_PERSON, name);
    did("person %.20s %s", name, number);
}
void wa_retry(int64_t message) { struct post *p = post(message); p->state = WA_SENDING; p->at = f.now; did("retry"); }
void wa_edit(int64_t message, const char *text)
{
    struct post *p = post(message);
    free(p->text);
    p->text = strdup(text);
    p->edited = true;
    did("edit %.40s", text);
}
void wa_delete(int64_t message, bool everyone)
{
    struct post *p = post(message);
    if (everyone) {
        p->type = WA_DELETED;
        p->text[0] = p->reactions[0] = 0;
        p->picture = NOTHING;
    } else drop((int)(p - f.posts));
    did("delete %d", everyone);
}
void wa_react(int64_t message, const char *emoji)
{
    struct post *p = post(message);
    p->reacted += !!*emoji - !!*p->reactions;
    copy(p->reactions, WA_EMOJI, emoji);
    did("react %s", emoji);
}
void wa_star(int64_t message, bool on) { post(message)->starred = on; did("star %d", on); }
void wa_forward(int64_t message, int64_t chat)
{
    struct post from = *post(message), *p = mine(chat, from.type, from.text);
    p->picture = from.picture;
    p->forwarded = true;
    did("forward %d", (int)chat);
}
int wa_starred_count(void)
{
    int n = 0;
    for (int i = 0; i < f.post_count; ++i) n += f.posts[i].starred;
    return n;
}
bool wa_starred(int i, int64_t *chat, struct wa_message *out)
{
    for (int k = f.post_count - 1; k >= 0; --k)
        if (f.posts[k].starred && !i--) { *chat = f.posts[k].chat; give(&f.posts[k], out); return true; }
    return false;
}
bool wa_poll(int64_t message, struct wa_poll *out)
{
    *out = f.poll;
    return post(message) && post(message)->type == WA_POLL;
}
void wa_vote(int64_t message, unsigned options)
{
    (void)message;
    for (int i = 0; i < f.poll.count; ++i) {
        bool on = options >> i & 1;
        f.poll.option[i].votes += on - f.poll.option[i].mine;
        f.poll.option[i].mine = on;
    }
    did("vote %x", options);
}
bool wa_place(int64_t message, double *latitude, double *longitude)
{
    *latitude = 51.5416;
    *longitude = -0.0251;
    return post(message) && post(message)->type == WA_PLACE;
}
bool wa_person(int64_t message, char name[WA_NAME], char number[WA_NUMBER])
{
    copy(name, WA_NAME, post(message) ? post(message)->text : "");
    copy(number, WA_NUMBER, "020 7946 0177");
    return post(message) && post(message)->type == WA_PERSON;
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
static float moment; // Of a video, from 0 to 1
static uint16_t pixel(enum picture what, float x, float y, bool *clear)
{
    float c[3] = { 1, 2, 3 };
    if (what == ROLL) { x += .5F - moment; what = BALL; }
    if (what == LAKE) lake(x, y, c);
    else if (what == BALL) ball(x, y, c);
    else if (what == CAKE) cake(x, y, c);
    else cat(x, y, c);
    *clear = what == CAT && c[0] < 2;
    for (int i = 0; i < 3; ++i) c[i] = c[i] < 0 ? 0 : c[i] > 255 ? 255 : c[i];
    return (uint16_t)((int)c[0] >> 3 << 11 | (int)c[1] >> 2 << 5 | (int)c[2] >> 3);
}
bool wa_small(int64_t message, uint16_t *rgb565, int room)
{
    const struct post *p = post(message);
    struct wa_message m;
    if (!p || !p->picture) return false;
    give(p, &m);
    if (m.width * m.height > room) return false;
    for (int y = 0; y < m.height; ++y) for (int x = 0; x < m.width; ++x) {
        bool clear;
        uint16_t c = pixel(p->picture, ((float)x + .5F)/(float)m.width, ((float)y + .5F)/(float)m.height, &clear);
        *rgb565++ = clear ? WA_CLEAR : c;
    }
    return true;
}
void wa_fetch(int64_t message)
{
    struct post *p = post(message);
    if (p->file != WA_NOT_HERE) return;
    p->file = WA_COMING;
    p->at = f.now;
    did("fetch");
}
void wa_show(const struct wa_view *view) { f.view = *view; f.changed = true; }
const uint16_t *wa_shown(int *width, int *height)
{
    static uint16_t *full;
    static struct wa_view drawn;
    static const struct post choice = { .picture = LAKE, .file = WA_HERE };
    const struct post *p = f.view.message == WA_PICK ? &choice : post(f.view.message);
    if (!p || !p->picture || p->file != WA_HERE) return NULL;
    float ratio = p->picture == CAT ? 1 : p->picture == CAKE ? .75F : 4/3.F;
    if (f.view.turned) ratio = 1/ratio;
    float tall = (float)f.view.width / ratio;
    if (tall > (float)f.view.height) tall = (float)f.view.height;
    int h = (int)(tall*(float)f.view.zoom), w = (int)(tall*ratio*(float)f.view.zoom + .5F), all_w = w, all_h = h;
    if (w > f.view.width) w = f.view.width;
    if (h > f.view.height) h = f.view.height;
    *width = w;
    *height = h;
    struct wa_audio a;
    wa_audio(&a);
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
unsigned wa_small_turn(void) { return 0; }
bool wa_file(int64_t message, char path[WA_PATH])
{
    const struct post *p = post(message);
    snprintf(path, WA_PATH, "/tmp/%s", p && p->type == WA_FILE ? p->text : "WhatsApp 1.jpg");
    did("file");
    return p && p->file == WA_HERE;
}
static enum wa_picked picked;
bool wa_pick(const char *path) { did("pick %.40s", path); picked = WA_PICKED; return true; }
enum wa_picked wa_picked(void) { return picked; }

// --- sounds ---

static int heard(void) { return f.audio.ms + (f.audio.paused || f.audio.recorded ? 0 : (int)(f.now - f.sound_at)); }
void wa_audio(struct wa_audio *out)
{
    *out = f.audio;
    if (out->message || out->recording) out->ms = heard();
    if (out->recording) out->level = 30 + (int)(out->ms/7 % 53);
}
void wa_play(int64_t message)
{
    struct post *p = post(message);
    if (f.audio.message != message || !message) f.audio = (struct wa_audio){ .message = message, .length = p ? p->seconds*1000 : 4000 };
    else {
        f.audio.ms = heard();
        f.audio.paused = !f.audio.paused;
    }
    f.sound_at = f.now;
    if (p) p->heard = true;
    did("play");
}
void wa_play_from(int ms)
{
    f.audio.ms = ms < 0 ? 0 : ms > f.audio.length ? f.audio.length : ms;
    f.sound_at = f.now;
    did("from %d", f.audio.ms);
}
void wa_play_stop(void) { f.audio = (struct wa_audio){0}; did("quiet"); }
void wa_record(void) { f.audio = (struct wa_audio){ .recording = true }; f.sound_at = f.now; did("record"); }
void wa_record_stop(void)
{
    f.audio = (struct wa_audio){ .recorded = true, .length = heard(), .ms = heard() };
    did("recorded");
}
void wa_record_drop(void) { f.audio = (struct wa_audio){0}; did("drop"); }
void wa_record_send(int64_t chat)
{
    struct post *p = mine(chat, WA_VOICE, "");
    p->seconds = (heard() + 500)/1000;
    p->file = WA_HERE;
    f.audio = (struct wa_audio){0};
    did("voice %d", p->seconds);
}

// --- choices ---

int wa_choice(enum wa_choice choice) { return f.choices[choice]; }
void wa_choose(enum wa_choice choice, int value) { f.choices[choice] = value; did("choose %d %d", choice, value); }
void wa_tidy(void)
{
    for (int i = 0; i < f.post_count; ++i) if (f.posts[i].file == WA_HERE) f.posts[i].file = WA_NOT_HERE;
    did("tidy");
}
bool wa_event(struct wa_event *out)
{
    if (!f.event_count) return false;
    *out = f.events[0];
    memmove(f.events, f.events + 1, --f.event_count * sizeof *f.events);
    return true;
}

// --- time ---

static bool due(int64_t at) { return at && f.now >= at; }
bool wa_update(int64_t now)
{
    f.now = now;
    if (!f.on) return false;
    if (f.status.link == WA_LINKING && !*f.status.code && !*f.status.typed && due(f.linked_at - LINKED_AFTER)) {
        if (*f.status.number) copy(f.status.typed, sizeof f.status.typed, "FL1P2720");
        else {
            // As long as a real one, and it links nothing.
            for (int i = 0; i < 277; ++i) f.status.code[i] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"[i*i*7 % 64];
            f.status.code[277] = 0;
        }
        f.changed = true;
    }
    if (due(f.linked_at)) fake_wa_start(now);
    if (due(f.found_at)) {
        f.search = f.found ? WA_FOUND : WA_NOT_THERE;
        f.found_at = 0;
        f.changed = true;
    }
    for (int i = 0; i < f.post_count; ++i) {
        struct post *p = &f.posts[i];
        int64_t age = now - p->at;
        enum wa_state state = p->state;
        if (p->file == WA_COMING && age >= FETCH_MS) { p->file = WA_HERE; f.changed = true; }
        if (!p->at || p->state == WA_RECEIVED || p->state == WA_FAILED || f.status.online != WA_ONLINE) continue;
        if (state == WA_SENDING && age >= SENT_AFTER) state = WA_SENT;
        if (state == WA_SENT && age >= DELIVERED_AFTER) state = WA_DELIVERED;
        if (state == WA_DELIVERED && age >= READ_AFTER) state = WA_READ;
        if (state != p->state) { p->state = state; f.changed = true; }
    }
    if (f.reply_at && now >= f.reply_at - REPLY_AFTER + TYPING_AFTER && f.status.online == WA_ONLINE && room(f.reply_to)) {
        struct room *r = room(f.reply_to);
        if (!*r->c.typing) {
            fill(r);
            copy(r->c.typing, WA_NAME, r->people ? r->people[0] : r->c.name);
            f.changed = true;
        }
        if (now >= f.reply_at) {
            f.reply_at = 0;
            fake_wa_text(f.reply_to, r->people ? r->people[0] : NULL, "Sounds good 👍");
        }
    }
    if (f.audio.message && !f.audio.paused && heard() >= f.audio.length) wa_play_stop();
    bool changed = f.changed || (f.audio.message && !f.audio.paused) || f.audio.recording;
    f.changed = false;
    return changed;
}
int wa_wait(struct pollfd *peer, int timeout, int64_t now)
{
    (void)now;
    peer->fd = -1;
    if (!f.on) return timeout;
    bool lively = f.reply_at || f.found_at || f.linked_at || f.audio.message || f.audio.recording;
    for (int i = 0; i < f.post_count; ++i)
        lively |= f.posts[i].file == WA_COMING || (f.posts[i].at && f.posts[i].state > WA_RECEIVED && f.posts[i].state < WA_READ);
    return lively && f.status.online == WA_ONLINE && (timeout < 0 || timeout > 200) ? 200 : timeout;
}
void wa_start(void) {}
void wa_front(bool shown, bool lit, bool wifi) { (void)shown, (void)lit, (void)wifi; }
bool wa_awake(int64_t *look_at) { *look_at = 0; return false; }
void wa_close(void) {}

void fake_wa_word(const char *word)
{
    if (!strcmp(word, "unlinked")) fake_wa_link(WA_UNLINKED, WA_FINE);
    else if (!strcmp(word, "passkey")) fake_wa_link(WA_UNLINKED, WA_PASSKEY);
    else if (!strcmp(word, "absent")) fake_wa_link(WA_ABSENT, WA_FINE);
    else if (!strcmp(word, "offline")) fake_wa_online(WA_OFFLINE);
    else if (!strcmp(word, "connecting")) fake_wa_online(WA_CONNECTING);
    else if (!strcmp(word, "online")) fake_wa_online(WA_ONLINE);
    else if (!strcmp(word, "ring")) fake_wa_ring(FAKE_WA_SAM);
    else if (!strcmp(word, "text")) fake_wa_text(FAKE_WA_ALEX, NULL, "Kettle is on ☕");
}

// --- the samples ---

static struct post *said(int chat, const char *from, int64_t ago, enum wa_type type, const char *text)
{
    struct post *p = store(chat, from, type, text, wall_clock(f.now) - ago);
    p->at = 0;
    if (!from) p->state = WA_READ;
    return p;
}

void fake_wa_start(int64_t now)
{
    f.now = now;
    while (f.post_count) free(f.posts[--f.post_count].text);
    f.room_count = f.event_count = 0;
    f.search = WA_IDLE;
    f.reply_at = f.found_at = 0;
    f.audio = (struct wa_audio){0};
    f.on = true;
    fake_wa_link(WA_LINKED, WA_FINE);
    f.status.loading = -1;
    copy(f.status.name, WA_NAME, "Robin");
    copy(f.status.number, WA_NUMBER, "07700 900811");
    f.choices[WA_STAY] = f.choices[WA_RECEIPTS] = f.choices[WA_LOAD] = f.choices[WA_GROUPS] = 1;
    static const char *const names[][2] = { { "Mum", "020 7946 0112" }, { "Sunday football", NULL }, { "Alex Morgan", "07700 900142" },
        { "Flat 4B", NULL }, { "Jamie Chen", "07700 900317" }, { "Riley Park", "07700 900468" }, { "Sam Okafor", "07700 900555" },
        { "Élodie Martin", "07700 900623" }, { "Book club", NULL } };
    static const char *const abouts[] = { "Gone to the garden", "Every Sunday at ten, at the park. Bring both shirts.",
        "Available", "Bins: Tuesday. Rent: the first.", "At work", "", "Hey there! I am using WhatsApp.", "🌊", "One book a month" };
    for (int i = 0; i < COUNT(names); ++i) new_room(names[i][0], names[i][1], abouts[i]);
    room(FAKE_WA_MUM)->c.pinned = true;
    room(FAKE_WA_FOOTBALL)->people = football;
    room(FAKE_WA_FOOTBALL)->c.mentioned = true;
    room(FAKE_WA_FLAT)->people = flat;
    room(FAKE_WA_BOOKS)->people = books;
    room(FAKE_WA_BOOKS)->c.archived = room(FAKE_WA_BOOKS)->c.muted = true;
    f.poll = (struct wa_poll){ .count = 3, .option = { { "Curry", 2, false }, { "Pizza", 1, true }, { "Something green", 0, false } } };
    struct post *p;
    said(FAKE_WA_BOOKS, "Nora", 9*(int64_t)DAY, WA_WORDS, "Next one is at mine.");
    said(FAKE_WA_ELODIE, "Élodie Martin", 5*DAY, WA_WORDS, "Did you find the tickets?");
    copy(room(FAKE_WA_ELODIE)->draft, WA_TEXT, "Yes! They were in");
    said(FAKE_WA_SAM, NULL, 3*DAY + 2*HOUR, WA_WORDS, "I'll ring you tomorrow");
    said(FAKE_WA_SAM, "Sam Okafor", 2*DAY + 3*HOUR, WA_CALL, "");
    said(FAKE_WA_RILEY, "Riley Park", DAY + 5*HOUR, WA_WORDS, "How was the dentist?");
    p = said(FAKE_WA_RILEY, "Riley Park", DAY + 4*HOUR, WA_VOICE, "");
    p->seconds = 42; p->file = WA_HERE; p->bytes = 84000;
    said(FAKE_WA_JAMIE, "Jamie Chen", 9*HOUR, WA_WORDS, "Can you get milk on the way home? And maybe some bread, if they still have the good one.");
    said(FAKE_WA_JAMIE, NULL, 8*HOUR + 50*MIN, WA_WORDS, "Got both 🥛");
    said(FAKE_WA_FLAT, "", 7*DAY, WA_NEWS, "Jamie Chen added you");
    said(FAKE_WA_FLAT, "Élodie Martin", 8*HOUR, WA_WORDS, "Friday dinner at ours?");
    said(FAKE_WA_FLAT, "Jamie Chen", 7*HOUR + 40*MIN, WA_POLL, "What shall we cook on Friday?");
    said(FAKE_WA_FLAT, NULL, 7*HOUR, WA_WORDS, "I'll bring the drinks");
    p = said(FAKE_WA_ALEX, "Alex Morgan", DAY + 2*HOUR, WA_FILE, "Cabin booking.pdf");
    p->bytes = 214000;
    said(FAKE_WA_ALEX, NULL, DAY + HOUR, WA_WORDS, "Booked! Two nights, and the boat is included.")->starred = true;
    p = said(FAKE_WA_ALEX, "Alex Morgan", 64*MIN, WA_PHOTO, "Look at this place!");
    p->picture = LAKE; p->file = WA_HERE; p->bytes = 180000; copy(p->reactions, WA_EMOJI, "😍"); p->reacted = 1;
    p = said(FAKE_WA_ALEX, NULL, 58*MIN, WA_WORDS, "Wow 😍 is that the view from the cabin?");
    p->answers = p->id - 1;
    p = said(FAKE_WA_ALEX, "Alex Morgan", 52*MIN, WA_VOICE, "");
    p->seconds = 12; p->file = WA_HERE; p->bytes = 24000;
    said(FAKE_WA_ALEX, "Alex Morgan", 51*MIN, WA_PLACE, "Lakeside cabin");
    said(FAKE_WA_ALEX, NULL, 12*MIN, WA_WORDS, "On my way, there by six 🚗");
    p = said(FAKE_WA_FOOTBALL, "Tariq", 3*HOUR, WA_PHOTO, "New match ball!");
    p->picture = BALL; p->file = WA_HERE; p->bytes = 150000; copy(p->reactions, WA_EMOJI, "🔥👏"); p->reacted = 4;
    said(FAKE_WA_FOOTBALL, NULL, 2*HOUR, WA_WORDS, "Beautiful ⚽");
    p = said(FAKE_WA_FOOTBALL, "Jamie Chen", 2*HOUR - 5*MIN, WA_VIDEO, "It rolls!");
    p->picture = ROLL; p->file = WA_HERE; p->bytes = 1900000; p->seconds = 18;
    said(FAKE_WA_FOOTBALL, "Riley Park", 9*MIN, WA_WORDS, "Ten or half past?")->unread = true;
    said(FAKE_WA_FOOTBALL, "Sam Okafor", 7*MIN, WA_WORDS, "Ten. I have to leave at twelve.")->unread = true;
    p = said(FAKE_WA_FOOTBALL, "Alex Morgan", 4*MIN, WA_WORDS, "@Robin can you bring the pump?");
    p->unread = true;
    said(FAKE_WA_MUM, NULL, 30*HOUR, WA_WORDS, "Happy birthday Mum! 🎂🎉");
    p = said(FAKE_WA_MUM, "Mum", 29*HOUR, WA_PHOTO, "Thank you love ❤️ It was delicious");
    p->picture = CAKE; p->bytes = 210000;
    p = said(FAKE_WA_MUM, "Mum", 28*HOUR, WA_STICKER, "");
    p->picture = CAT; p->file = WA_HERE; p->bytes = 30000;
    said(FAKE_WA_MUM, NULL, 27*HOUR, WA_WORDS, "See you on Sunday");
}
