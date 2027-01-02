// All chats in one list: those of Signal and Telegram from net.h, and the texts that
// the phone's own records keep. A text needs neither an account nor the service.
#include "net.h"
#include "calls.h"
#include "lang.h"
#include "platform.h"
#include "text.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Texts are told apart by where their ids begin. A chat's is the place of its number
// in the list below, which lasts as long as the shell runs.
#define TEXTS (1LL << 48)
enum { OWN = 64, STARS = 64 };

static char (*numbers)[PHONE_NUMBER];
static int number_count;
static struct talk_chat *all;
static int count, room;
static bool stale = true;
static enum talk_search search;
static int64_t sought;            // The chat by text with whom was looked for

// What the owner did with a conversation. The phone's records only know its texts.
static struct own { char number[PHONE_NUMBER]; bool archived, pinned, muted; } own[OWN];
static struct star { int64_t id, when; char number[PHONE_NUMBER]; } stars[STARS]; // The newest first
static int own_count = -1, star_count;

static bool is_text(int64_t id) { return id >= TEXTS; }
static const char *number_of(int64_t chat)
{
    return is_text(chat) && chat - TEXTS < number_count ? numbers[chat - TEXTS] : "";
}

// The same number may come with its country code or without.
static bool same(const char *a, const char *b) { return !strcmp(a, b) || phone_same_number(a, b); }

static int64_t id_of(const char *number)
{
    for (int i = 0; i < number_count; ++i) if (!strcmp(numbers[i], number)) return TEXTS + i;
    for (int i = 0; i < number_count; ++i) if (same(numbers[i], number)) return TEXTS + i;
    if (!(number_count & 63)) {
        void *more = realloc(numbers, (size_t)(number_count + 64) * sizeof *numbers);
        if (!more) return 0;
        numbers = more;
    }
    COPY(numbers[number_count], number);
    return TEXTS + number_count++;
}

int64_t talk_text_chat(const char *number)
{
    struct conversation c;
    for (int i = 0; phone_conversations(i, &c, 1); ++i) if (same(c.number, number)) return id_of(c.number);
    return id_of(number);
}

static void load(void)
{
    if (own_count >= 0) return;
    int size = store_load("texts", own, sizeof own), starred = store_load("text-stars", stars, sizeof stars);
    own_count = size > 0 && size % (int)sizeof *own == 0 ? size / (int)sizeof *own : 0;
    star_count = starred > 0 && starred % (int)sizeof *stars == 0 ? starred / (int)sizeof *stars : 0;
    for (int i = 0; i < own_count; ++i) own[i].number[PHONE_NUMBER - 1] = 0;
    for (int i = 0; i < star_count; ++i) stars[i].number[PHONE_NUMBER - 1] = 0;
}

static struct own *find_own(const char *number)
{
    load();
    for (int i = 0; i < own_count; ++i) if (same(own[i].number, number)) return &own[i];
    return NULL;
}

static void save_own(struct own *o)
{
    if (o && !o->archived && !o->pinned && !o->muted) *o = own[--own_count];
    store_save("texts", own, own_count * (int)sizeof *own);
    stale = true;
}

static void save_stars(void) { store_save("text-stars", stars, star_count * (int)sizeof *stars); stale = true; }

static void drop_star(int i) { memmove(stars + i, stars + i + 1, (size_t)(--star_count - i) * sizeof *stars); }

// --- chats ---

static void describe(int64_t id, const struct conversation *from, struct talk_chat *c)
{
    const char *number = number_of(id);
    char clean[PHONE_NUMBER];
    const struct own *o = find_own(number);
    bool known = phone_dialable(number, clean);
    *c = (struct talk_chat){ .id = id, .net = TALK_SMS, .callable = known, .closed = !known };
    if (o) { c->archived = o->archived; c->pinned = o->pinned; c->muted = o->muted; }
    if (known) COPY(c->number, number);
    if (from && *from->name) COPY(c->name, from->name);
    else if (!phone_name(number, c->name)) COPY(c->name, *number ? calls_number(number) : T("Private number"));
    if (!from) return;
    c->when = from->when;
    c->unread = from->unread;
    c->draft = from->draft;
    c->state = from->failed ? TALK_FAILED : from->mine ? TALK_SENT : TALK_RECEIVED;
    COPY(c->last, *from->text ? from->text : T("Picture message"));
}

static int by_time(const void *a, const void *b)
{
    const struct talk_chat *x = a, *y = b;
    return x->pinned != y->pinned ? y->pinned - x->pinned : x->when != y->when ? (x->when < y->when) - (x->when > y->when) : (x->id < y->id) - (x->id > y->id);
}

// Good until the shell's next round.
static void gather(void)
{
    struct conversation c;
    if (!stale) return;
    int others, texts = phone_conversation_count();
    const struct talk_chat *net = net_chats(&others);
    if (others + texts > room) {
        void *more = realloc(all, (size_t)(others + texts + 16) * sizeof *all);
        if (!more) return;
        all = more;
        room = others + texts + 16;
    }
    count = others;
    if (others) memcpy(all, net, (size_t)others * sizeof *all);
    for (int i = 0; i < texts && phone_conversations(i, &c, 1); ++i) {
        int64_t id = id_of(c.number);
        struct own *o = find_own(c.number);
        // Something new brings it back.
        if (o && o->archived && !o->muted && c.unread) { o->archived = false; save_own(o); }
        if (id) describe(id, &c, &all[count++]);
    }
    qsort(all, (size_t)count, sizeof *all, by_time);
    stale = false;
}

static bool listed(const struct talk_chat *c, bool archived, const char *filter)
{
    return filter && *filter ? phone_matches(filter, c->name, c->number) : c->archived == archived;
}
int talk_chat_count(bool archived, const char *filter)
{
    int n = 0;
    gather();
    for (int i = 0; i < count; ++i) n += listed(&all[i], archived, filter);
    return n;
}
bool talk_chats(bool archived, const char *filter, int i, struct talk_chat *out)
{
    gather();
    for (int k = 0; i >= 0 && k < count; ++k)
        if (listed(&all[k], archived, filter) && !i--) { *out = all[k]; return true; }
    return false;
}
bool talk_chat(int64_t id, struct talk_chat *out)
{
    if (!is_text(id)) return net_chat(id, out);
    if (id - TEXTS >= number_count) return false;
    gather();
    for (int i = 0; i < count; ++i) if (all[i].id == id) { *out = all[i]; return true; }
    describe(id, NULL, out);       // Nothing was written yet.
    return true;
}
int talk_unread(void)
{
    int n = net_unread(), waiting = phone_unread();
    struct conversation c;
    for (int i = 0; waiting > 0 && phone_conversations(i, &c, 1); ++i) {
        if (!c.unread) continue;
        const struct own *o = find_own(c.number);
        waiting -= c.unread;
        n += !o || !o->muted;
    }
    return n;
}
void talk_open(int64_t chat)
{
    net_open(is_text(chat) ? 0 : chat);
    struct talk_chat c;
    if (is_text(chat) && talk_chat(chat, &c) && c.unread) {
        phone_conversation_read(number_of(chat));
        stale = true;
    }
}
void talk_typing(int64_t chat) { if (!is_text(chat)) net_typing(chat); }

void talk_draft(int64_t chat, char out[TALK_TEXT])
{
    if (is_text(chat)) phone_draft(number_of(chat), out); else net_draft(chat, out);
}
void talk_draft_save(int64_t chat, const char *text)
{
    if (is_text(chat)) phone_draft_save(number_of(chat), text); else net_draft_save(chat, text);
    stale = true;
}

void talk_mark(int64_t chat, enum talk_mark mark, bool on)
{
    stale = true;
    if (!is_text(chat)) { net_mark(chat, mark, on); return; }
    const char *number = number_of(chat);
    if (mark == TALK_UNREAD && !on) phone_conversation_read(number);
    if (mark > TALK_MUTE) return;
    struct own *o = find_own(number);
    if (!o) {
        if (own_count == OWN) memmove(own, own + 1, (size_t)--own_count * sizeof *own);
        o = &own[own_count++];
        *o = (struct own){0};
        COPY(o->number, number);
    }
    *(mark == TALK_ARCHIVE ? &o->archived : mark == TALK_PIN ? &o->pinned : &o->muted) = on;
    save_own(o);
}

void talk_clear(int64_t chat)
{
    stale = true;
    if (!is_text(chat)) { net_clear(chat); return; }
    const char *number = number_of(chat);
    struct own *o = find_own(number);
    phone_conversation_delete(number);
    if (o) { *o = (struct own){0}; save_own(o); }
    int had = star_count;
    for (int i = star_count; i--;) if (same(stars[i].number, number)) drop_star(i);
    if (star_count != had) save_stars();
}

// A name for it that outlasts the shell, for notices
void talk_key(int64_t chat, char *out, int size)
{
    if (is_text(chat)) snprintf(out, (size_t)size, "=%s", number_of(chat));
    else snprintf(out, (size_t)size, "#%lld", (long long)chat);
}
int64_t talk_by_key(const char *key)
{
    return *key == '=' ? talk_text_chat(key + 1) : *key == '#' ? strtoll(key + 1, NULL, 10) : 0;
}

// --- who can be written to, and how ---

void talk_find(const char *number)
{
    struct talk_status s;
    char clean[PHONE_NUMBER];
    talk_status(&s);
    sought = phone_dialable(number, clean) ? talk_text_chat(number) : 0;
    search = s.accounts ? TALK_ASKING : TALK_FOUND;
    if (s.accounts) net_find(number);
}
enum talk_search talk_found(int64_t chat[TALK_WAYS])
{
    enum talk_search is = search;
    memset(chat, 0, TALK_WAYS * sizeof *chat);
    if (is == TALK_ASKING) is = net_found(chat);
    chat[TALK_SMS] = sought;
    if (is != TALK_ASKING) search = TALK_IDLE;
    return is;
}
void talk_group(enum talk_net net, const char *name, const char *const *numbers, int count)
{
    sought = 0;
    search = TALK_ASKING;
    net_group(net, name, numbers, count);
}
int64_t talk_latest(const char *number)
{
    gather();
    const struct talk_chat *best = NULL;
    for (int i = 0; i < count; ++i) {
        const struct talk_chat *c = &all[i];
        if (!c->group && *c->number && phone_same_number(c->number, number) && (!best || c->when > best->when)) best = c;
    }
    return best ? best->id : 0;
}
int64_t talk_caller(const char *number, enum talk_net net)
{
    gather();
    for (int i = 0; i < count; ++i)
        if (all[i].net == net && !all[i].group && all[i].callable && *all[i].number && phone_same_number(all[i].number, number)) return all[i].id;
    return 0;
}

// --- messages ---

static void give(const char *number, const struct sms *s, struct talk_message *m)
{
    static const enum talk_state states[] = {
        [SMS_RECEIVED] = TALK_RECEIVED, [SMS_SENDING] = TALK_SENDING, [SMS_SENT] = TALK_SENT, [SMS_DELIVERED] = TALK_DELIVERED, [SMS_FAILED] = TALK_FAILED
    };
    *m = (struct talk_message){ .id = TEXTS + s->id, .when = s->when, .state = states[s->state] };
    if (!*s->text) m->type = TALK_UNKNOWN;
    COPY(m->text, *s->text ? s->text : T("Picture message, can't be shown"));
    if (s->state == SMS_RECEIVED && !phone_name(number, m->from)) COPY(m->from, *number ? calls_number(number) : T("Private number"));
    load();
    for (int i = 0; i < star_count; ++i) m->starred |= stars[i].id == s->id;
}
int talk_message_count(int64_t chat) { return is_text(chat) ? phone_sms_count(number_of(chat)) : net_message_count(chat); }
bool talk_message(int64_t chat, int back, struct talk_message *out)
{
    struct sms s;
    if (!is_text(chat)) return net_message(chat, back, out);
    if (!phone_sms(number_of(chat), back, &s)) return false;
    give(number_of(chat), &s, out);
    return true;
}

// A newer text has a larger id, so halving finds it among thousands.
static int place_of(const char *number, int64_t id)
{
    static int last;               // It's mostly the same one again.
    struct sms s;
    int low = 0, high = phone_sms_count(number) - 1;
    for (int at = last <= high ? last : high; low <= high; at = (low + high)/2) {
        if (!phone_sms(number, at, &s)) return -1;
        if (s.id == id) return last = at;
        if (s.id > id) low = at + 1; else high = at - 1;
    }
    return -1;
}
int talk_message_back(int64_t chat, int64_t id)
{
    return is_text(chat) ? is_text(id) ? place_of(number_of(chat), id - TEXTS) : -1 : net_message_back(chat, id);
}

// The open chat is where a message of this id is.
static bool text_of(int64_t chat, int64_t message, struct sms *out)
{
    int at = place_of(number_of(chat), message - TEXTS);
    return at >= 0 && phone_sms(number_of(chat), at, out);
}

static bool send(int64_t chat, const char *text, int64_t answers)
{
    stale = true;
    if (is_text(chat)) return phone_sms_send(number_of(chat), text);
    net_send(chat, text, answers);
    return true;
}
bool talk_send(int64_t chat, const char *text, int64_t answers)
{
    // A text stays a draft until the phone's service has it, or it could get lost. That
    // one takes the draft away by itself.
    char saved[TALK_TEXT];
    talk_draft(chat, saved);
    if (is_text(chat) && strcmp(saved, text)) talk_draft_save(chat, text);
    if (!send(chat, text, answers)) return false;
    if (!is_text(chat) && *saved) talk_draft_save(chat, "");
    return true;
}
bool talk_send_place(int64_t chat, double latitude, double longitude)
{
    char text[80];
    if (!is_text(chat)) { net_send_place(chat, latitude, longitude); return true; }
    snprintf(text, sizeof text, "https://maps.google.com/?q=%.6f,%.6f", latitude, longitude);
    return send(chat, text, 0);
}
bool talk_send_person(int64_t chat, const char *name, const char *number)
{
    char text[PHONE_NAME + PHONE_NUMBER + 2];
    if (!is_text(chat)) { net_send_person(chat, name, number); return true; }
    snprintf(text, sizeof text, "%s %s", name, number);
    return send(chat, text, 0);
}
void talk_retry(int64_t message) { if (is_text(message)) phone_sms_retry(message - TEXTS); else net_retry(message); }

void talk_delete(int64_t message, bool everyone)
{
    stale = true;
    if (!is_text(message)) { net_delete(message, everyone); return; }
    talk_star(message, 0, false);
    phone_sms_delete(message - TEXTS);
}

void talk_star(int64_t message, int64_t chat, bool on)
{
    if (!is_text(message)) { net_star(message, on); return; }
    struct sms s;
    int64_t id = message - TEXTS;
    load();
    int had = star_count;
    for (int i = star_count; i--;) if (stars[i].id == id) drop_star(i);
    if (!on && star_count == had) return;
    if (on && text_of(chat, message, &s)) {
        int at = 0;
        if (star_count == STARS) --star_count;
        while (at < star_count && stars[at].when > s.when) ++at;
        memmove(stars + at + 1, stars + at, (size_t)(star_count++ - at) * sizeof *stars);
        stars[at] = (struct star){ .id = id, .when = s.when };
        COPY(stars[at].number, number_of(chat));
    }
    save_stars();
}
int talk_starred_count(void) { load(); return net_starred_count() + star_count; }
bool talk_starred(int i, int64_t *chat, struct talk_message *out)
{
    // Both are in order, so the newer one of their first is next.
    struct sms s;
    int mine = 0, theirs = 0;
    bool more = net_starred(0, chat, out);
    for (load();; --i) {
        bool text = mine < star_count && (!more || stars[mine].when > out->when);
        if (!text && !more) return false;
        if (text && !i) {
            int at = place_of(stars[mine].number, stars[mine].id);
            *chat = id_of(stars[mine].number);
            if (at < 0 || !phone_sms(stars[mine].number, at, &s)) return false;
            give(stars[mine].number, &s, out);
            return true;
        }
        if (!i) return true;
        if (text) ++mine; else more = net_starred(++theirs, chat, out);
    }
}

// As a text there's only room for words.
static bool as_words(const struct talk_message *m, char out[TALK_TEXT])
{
    double latitude, longitude;
    char name[TALK_NAME], number[TALK_NUMBER];
    if (m->type == TALK_WORDS) snprintf(out, TALK_TEXT, "%s", m->text);
    else if (m->type == TALK_PLACE && talk_place(m->id, &latitude, &longitude))
        snprintf(out, TALK_TEXT, "%.400s%shttps://maps.google.com/?q=%.6f,%.6f", m->text, *m->text ? "\n" : "", latitude, longitude);
    else if (m->type == TALK_PERSON && talk_person(m->id, name, number)) snprintf(out, TALK_TEXT, "%s %s", name, number);
    else return false;
    return true;
}
bool talk_can_forward(const struct talk_message *message, int64_t chat)
{
    return !is_text(chat) || message->type == TALK_WORDS || message->type == TALK_PLACE || message->type == TALK_PERSON;
}
bool talk_forward(const struct talk_message *message, int64_t chat)
{
    char text[TALK_TEXT];
    if (!is_text(message->id) && !is_text(chat)) { net_forward(message->id, chat); return true; }
    return as_words(message, text) && send(chat, text, 0);
}

bool talk_update(int64_t now)
{
    stale = true;
    return net_update(now);
}
