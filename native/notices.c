#include "notices.h"
#include "app.h"
#include "calls.h"
#include "home.h"
#include "lang.h"
#include "os.h"
#include "phone/phone.h"
#include "platform.h"
#include "settings.h"
#include "text.h"
#include "tools/messages.h"
#include "web/app.h"
#include "when.h"
#include <stdio.h>
#include <string.h>

enum { KEPT = 20, ROWS = 64, BANNER_MS = 5000, TONE_MS = 2500, LIVE_OLD_MS = 180000, LIVE_END_MS = 3600000 };

// --- what other tools posted ---
static struct notice kept[KEPT]; // Oldest first
static int count = -1;
static struct notice banner;
static int64_t banner_until, tone_until;
static bool news;

static void load(void)
{
    if (count >= 0) return;
    int size = store_load("notices", kept, sizeof kept);
    count = size > 0 && size % (int)sizeof *kept == 0 ? size / (int)sizeof *kept : 0;
    for (int i = 0; i < count; ++i) kept[i].key[sizeof kept->key - 1] = kept[i].title[sizeof kept->title - 1] =
        kept[i].text[sizeof kept->text - 1] = kept[i].tool[sizeof kept->tool - 1] = kept[i].arg[sizeof kept->arg - 1] = 0;
}
static void save(void) { store_save("notices", kept, count * (int)sizeof *kept); }

static bool drop(const char *key)
{
    load();
    for (int i = 0; i < count; ++i) {
        if (key && strcmp(kept[i].key, key)) continue;
        memmove(kept + i, kept + i + 1, (size_t)(--count - i) * sizeof *kept);
        return true;
    }
    return false;
}

static void show(const struct notice *n)
{
    banner = *n;
    banner_until = os_now() + BANNER_MS;
    news = true;
}

void notice_post(const struct notice *n)
{
    drop(n->key);
    if (count == KEPT) drop(NULL);
    kept[count++] = *n;
    save();
    show(n);
}

void notice_clear(const char *key) { if (drop(key)) save(); }
int notice_count(void) { load(); return count; }

void notices_sound(void)
{
    if (os_phone()->call) return;
    alert_play(ALERT_MESSAGE);
    if (!setting(SET_profile)) tone_until = os_now() + TONE_MS;
}

// --- what goes on ---
enum { LIVES = 4, LIVE_SHORT_H = 36 };
static struct live { struct live_notice n; bool old; int64_t heard; } lives[LIVES]; // The one that told something last is first
static int live_count;
static const char LIVE[] = "live";

static struct live *live_at(const char *tool)
{
    for (int i = 0; i < live_count; ++i) if (!strcmp(lives[i].n.tool, tool)) return &lives[i];
    return NULL;
}

const struct live_notice *live_now(const char *tool)
{
    const struct live *l = live_at(tool);
    return l ? &l->n : NULL;
}

bool live_old(const char *tool)
{
    const struct live *l = live_at(tool);
    return l && l->old;
}

bool live_show(const struct live_notice *n, bool tell)
{
    struct live *l = live_at(n->tool), next = { .n = *n, .heard = os_now() };
    bool changed = tell || !l || l->old || strcmp(l->n.title, n->title) || strcmp(l->n.text, n->text) || strcmp(l->n.tag, n->tag);
    if (!l) {
        if (live_count < LIVES) ++live_count;
        memmove(lives + 1, lives, (size_t)(live_count - 1) * sizeof *l);
        *lives = next;
    } else if (tell) {
        memmove(lives + 1, lives, (size_t)(l - lives) * sizeof *l);
        *lives = next;
    } else *l = next;
    if (!tell) return changed;
    struct notice line = { .when = wall_clock(next.heard) };
    COPY(line.key, LIVE);
    COPY(line.title, n->title);
    COPY(line.text, n->text);
    COPY(line.tool, n->tool);
    notices_sound();
    show(&line);
    return true;
}

static void live_drop(struct live *l)
{
    if (!strcmp(banner.key, LIVE) && !strcmp(banner.tool, l->n.tool)) banner_until = 0;
    memmove(l, l + 1, (size_t)(lives + --live_count - l) * sizeof *l);
}

void live_end(const char *tool)
{
    struct live *l = live_at(tool);
    if (l) live_drop(l);
}

// Each of them gets old and goes by itself.
static bool live_tick(int64_t now)
{
    bool changed = false;
    for (int i = live_count; i--;) {
        int64_t age = now - lives[i].heard;
        if (!lives[i].old && age >= LIVE_OLD_MS) lives[i].old = changed = true;
        if (age < LIVE_END_MS) continue;
        live_drop(&lives[i]);
        changed = true;
    }
    return changed;
}

static const char *live_text(const struct live *l)
{
    static char text[80];
    char clock[16];
    clock_text(clock, sizeof clock, l->heard);
    snprintf(text, sizeof text, T("Last known at %s"), clock);
    return l->old ? text : l->n.text;
}

static enum ui_icon sign(const struct notice *n);
static int total(void);
int notices_live(int bottom)
{
    if (!live_count) return 0;
    const struct live *l = lives;
    // The closed phone may lie on a table, so it keeps a plate or a destination to itself if the owner wants that.
    bool named = l->old || !os_phone()->closed || setting(SET_cover_names);
    const char *tag = l->old ? "" : l->n.tag;
    struct notice of = {0};
    COPY(of.tool, l->n.tool);
    int h = named ? LIVE_H : LIVE_SHORT_H, y = bottom - h, x = UI_PAD + 30, w = ui_width(UI_BOLD, tag), top = y + (named ? 5 : 8);
    ui_fill(0, y, UI_W, h, UI_BG);
    ui_fill(0, y, UI_W, 1, UI_LINE);
    ui_icon(UI_PAD, y + (h - 24)/2 + 1, UI_M, sign(&of), UI_ACCENT);
    ui_text(UI_W - UI_PAD - w - 1, top, w + 1, UI_RIGHT, UI_BOLD, UI_ACCENT, tag);
    // The title says what happens, so it gets smaller before it gets cut.
    int room = UI_W - UI_PAD - x - (w ? w + 5 : 0);
    ui_text(x, top, room, UI_LEFT, ui_width(UI_BODY, l->n.title) <= room ? UI_BODY : UI_SMALL, UI_INK, l->n.title);
    if (!named) return h;
    // The cover has no other line for the rest.
    char all[12] = "";
    if (os_phone()->closed && total() > 1) snprintf(all, sizeof all, "%d", total());
    int beside = *all ? ui_width(UI_SMALL, all) + 8 : 0;
    ui_text(x, y + 26, UI_W - UI_PAD - x - beside, UI_LEFT, UI_SMALL, l->old ? UI_MUTED : UI_INK, live_text(l));
    if (*all) ui_text(UI_W - UI_PAD - beside, y + 26, beside + 1, UI_RIGHT, UI_SMALL, UI_ACCENT, all);
    return h;
}

// --- what the phone reports ---
static bool with(const struct notice *n, const char *chat) { return !strcmp(n->tool, "messages") && *n->arg && !strcmp(n->arg, chat); }

void notices_read(const char *chat)
{
    load();
    for (int i = count; i--;) if (with(&kept[i], chat)) notice_clear(kept[i].key);
    if (with(&banner, chat)) banner_until = 0;
}

// These wait until somebody has seen them.
static void keep(struct notice *n, int64_t now)
{
    n->when = wall_clock(now);
    notice_post(n);
}

static void not_sent(struct notice *n, int64_t now)
{
    snprintf(n->key, sizeof n->key, "unsent%.17s", n->arg);
    COPY(n->text, T("Message not sent"));
    keep(n, now);
}

static void chat_said(const struct talk_event *e, int64_t now)
{
    struct notice n = { .tool = "messages" };
    char text[TALK_START], what[TALK_START + 24], first[TALK_NAME], line[sizeof what + sizeof first + 2];
    COPY(n.title, *e->name ? e->name : T("Messages"));
    if (e->kind == TALK_SIGNED_OUT) {
        COPY(n.key, "signed-out");
        snprintf(n.text, sizeof n.text, T("Signed out of %s"), e->net == TALK_SIGNAL ? "Signal" : "Telegram");
        keep(&n, now);
        return;
    }
    if (e->kind == TALK_ASKS) {
        COPY(n.key, "asks");
        COPY(n.title, "Signal");
        COPY(n.text, T("Are you a person?"));
        keep(&n, now);
        return;
    }
    talk_key(e->chat, n.arg, sizeof n.arg);
    if (e->kind == TALK_ARRIVED) {
        COPY(text, e->text);
        readable(text);
        chat_about(what, sizeof what, e->type, text);
        chat_first_name(first, sizeof first, e->who);
        snprintf(line, sizeof line, "%s%s%s", first, *first ? ": " : "", what);
        COPY(n.text, line);
        notices_sound();
    } else if (e->kind == TALK_MISSED) COPY(n.text, T("Missed call"));
    else {
        not_sent(&n, now);
        return;
    }
    show(&n);
}

static void phone_said(const struct phone_event *e, int64_t now)
{
    struct notice n = { .tool = "messages" };
    COPY(n.title, *e->name ? e->name : *e->number ? calls_number(e->number) : T("Private number"));
    if (e->kind == PHONE_CALL_MISSED) {
        COPY(n.tool, "phone");
        COPY(n.arg, e->number);
        COPY(n.text, T("Missed call"));
        show(&n);
        return;
    }
    struct talk_chat c;
    int64_t chat = talk_text_chat(e->number);
    talk_key(chat, n.arg, sizeof n.arg);
    if (e->kind != PHONE_SMS_ARRIVED) not_sent(&n, now);
    else if (!talk_chat(chat, &c) || !c.muted) {
        COPY(n.text, e->text);
        notices_sound();
        show(&n);
    }
}

bool notices_tick(int64_t now)
{
    bool changed = false;
    struct phone_event e;
    for (; phone_event(&e); changed = true) phone_said(&e, now);
    for (struct talk_event w; talk_event(&w); changed = true) chat_said(&w, now);
    if (banner_until && now >= banner_until) {
        banner_until = 0;
        changed = true;
    }
    return live_tick(now) || changed;
}

int64_t notices_due(int64_t now)
{
    int64_t due = banner_until > now ? banner_until : APP_IDLE;
    for (const struct live *l = lives; l < lives + live_count; ++l) {
        int64_t next = l->heard + (l->old ? LIVE_END_MS : LIVE_OLD_MS);
        if (next < due) due = next;
    }
    return due;
}
int64_t notices_tone(int64_t now) { return tone_until > now && tone_until <= now + TONE_MS ? tone_until : APP_IDLE; }

void notices_hide(void) { banner_until = 0; }

bool notices_news(void)
{
    bool was = news;
    news = false;
    return was;
}

static enum ui_icon sign(const struct notice *n)
{
    if (!strcmp(n->tool, "phone")) return UI_ICON_CALL_MISSED;
    if (!strcmp(n->key, "battery")) return UI_ICON_BATTERY;
    const struct tool *t = *n->tool ? tool_at(tool_find(n->tool)) : NULL;
    return t ? t->icon : UI_ICON_BELL;
}

// What a phone that may lie on a table says: no names if the owner doesn't want that
static const char *title(const struct notice *n, bool named)
{
    if (named) return n->title;
    if (!strcmp(n->tool, "phone")) return T("Missed call");
    if (!strcmp(n->tool, "messages") && *n->arg) return T("New message"); // Otherwise it's about an account.
    return !strcmp(n->tool, "mail") || !strcmp(n->tool, "calendar") ? T(tool_at(tool_find(n->tool))->name) : n->title;
}

bool notices_banner(const struct phone *s, int y, int h, int64_t now)
{
    if (now >= banner_until) return false;
    // The closed phone shows the newest anyway.
    if (s->closed && !live_count) return false;
    // These have a place of their own for it, and the lock may be set to show nothing.
    if (!strcmp(banner.key, LIVE) && (s->closed || s->locked || s->page == HOME || (s->page == APP && s->app[0] == &web_app))) return false;
    // A locked or closed phone may lie on a table, so it doesn't show the text.
    bool open = !s->closed && !s->locked;
    char line[sizeof banner.title + sizeof banner.text + 2];
    if (open && *banner.text) snprintf(line, sizeof line, "%s: %s", banner.title, banner.text);
    else COPY(line, title(&banner, open || setting(s->closed ? SET_cover_names : SET_lock_notices)));
    ui_fill(0, y, UI_W, h, UI_BG);
    ui_fill(0, y, UI_W, 1, UI_LINE);
    ui_icon(UI_PAD, y + (h - 24)/2, UI_M, sign(&banner), UI_ACCENT);
    ui_text(UI_PAD + 32, y + (h - ui_height(UI_SMALL))/2 + 1, UI_W - 2*UI_PAD - 32, UI_LEFT, UI_SMALL, UI_INK, line);
    return true;
}

// --- the list ---
static struct item {
    enum { GOING, CALL, CHAT, POSTED, ALL } kind;
    int64_t id;               // The newest missed call from this number
    int times;
    struct notice n;
} items[ROWS + 1];
static int rows;
static struct ui_list list;
static char chosen[32];       // Kept while others arrive above it

static void name(char *out, int size, const struct item *i) { snprintf(out, size, "%d%.24s", i->kind, i->kind == POSTED ? i->n.key : i->kind == GOING ? i->n.tool : i->n.arg); }

static struct item *add(int kind, int64_t when)
{
    if (rows == ROWS) return NULL;
    // What goes on is at the top, and then the newest.
    int at = rows++;
    while (at && items[at-1].n.when < when) { items[at] = items[at-1]; --at; }
    items[at] = (struct item){ .kind = kind, .times = 1, .n.when = when };
    return &items[at];
}

static void collect(void)
{
    char line[TALK_START + 24];
    rows = 0;
    for (const struct live *l = lives; l < lives + live_count; ++l) {
        struct item *i = add(GOING, INT64_MAX);
        COPY(i->n.title, l->n.title);
        COPY(i->n.text, live_text(l));
        COPY(i->n.tool, l->n.tool);
        COPY(i->n.arg, l->n.arg);
    }
    struct call_record calls[20];
    int waiting = phone_missed();
    for (int first = 0, n; waiting > 0 && (n = phone_records(first, calls, 20)) > 0; first += n)
        for (int i = 0; i < n && waiting > 0; ++i) {
            if (calls[i].seen) continue;
            --waiting;
            struct item *same = NULL;
            for (int k = 0; k < rows && !same; ++k)
                if (items[k].kind == CALL && !strcmp(items[k].n.arg, calls[i].number)) same = &items[k];
            if (same) { ++same->times; continue; }
            if (!(same = add(CALL, calls[i].when))) break;
            same->id = calls[i].id;
            COPY(same->n.title, *calls[i].name ? calls[i].name : *calls[i].number ? calls_number(calls[i].number) : T("Private number"));
            COPY(same->n.arg, calls[i].number);
            COPY(same->n.tool, "phone");
        }
    struct talk_chat c;
    waiting = talk_unread();
    for (int i = 0; waiting > 0 && talk_chats(false, NULL, i, &c); ++i) {
        if (!c.unread || c.muted) continue;
        --waiting;
        struct item *t = add(CHAT, c.when);
        if (!t) break;
        t->times = c.unread;
        COPY(t->n.title, c.name);
        readable(c.last);
        chat_about(line, sizeof line, c.type, c.last);
        // A draft hides what it answers.
        COPY(t->n.text, c.draft || !*line ? T("New message") : line);
        talk_key(c.id, t->n.arg, sizeof t->n.arg);
        COPY(t->n.tool, "messages");
    }
    load();
    for (int i = 0; i < count; ++i) {
        struct item *p = add(POSTED, kept[i].when);
        if (p) p->n = kept[i];
    }
    for (int i = 0; i < rows; ++i) if (items[i].kind == CALL) {
        if (items[i].times == 1) COPY(items[i].n.text, T("Missed call"));
        else snprintf(items[i].n.text, sizeof items->n.text, T("%d missed calls"), items[i].times);
    }
    list.count = rows;
    if (rows - live_count > 1) items[list.count++] = (struct item){ .kind = ALL };
    for (int i = 0; i < list.count; ++i) {
        char each[sizeof chosen];
        name(each, sizeof each, &items[i]);
        if (!strcmp(each, chosen)) list.selected = i;
    }
    if (list.selected >= list.count) list.selected = list.count ? list.count - 1 : 0;
}

static int total(void)
{
    collect();
    return rows;
}

int notices_newest(int bottom)
{
    if (live_count) return notices_live(bottom);
    if (!total()) return 0;
    const struct notice *n = &items->n;
    char all[12];
    snprintf(all, sizeof all, "%d", rows);
    int y = bottom - NEWEST_H, x = UI_PAD + 32, w = ui_width(UI_SMALL, all), line = y + (NEWEST_H - ui_height(UI_SMALL))/2 + 1;
    ui_fill(0, y, UI_W, NEWEST_H, UI_BG);
    ui_fill(0, y, UI_W, 1, UI_LINE);
    ui_icon(UI_PAD, y + 3, UI_M, sign(n), UI_ACCENT);
    ui_text(x, line, UI_W - UI_PAD - x - w - 8, UI_LEFT, UI_SMALL, UI_INK, title(n, setting(SET_cover_names)));
    ui_text(UI_W - UI_PAD - w - 1, line, w + 1, UI_RIGHT, UI_SMALL, UI_ACCENT, all);
    return NEWEST_H;
}

int notices_signs(enum ui_icon out[5])
{
    bool message = ui_status.unread > 0, other = false;
    load();
    for (int i = 0; i < count; ++i) {
        // The battery has its own sign, and the count of mails is in the status.
        if (!strcmp(kept[i].tool, "messages")) message = true;
        else if (strcmp(kept[i].tool, "mail") && strcmp(kept[i].key, "battery")) other = true;
    }
    const struct { bool on; enum ui_icon icon; } all[] = {
        { ui_status.missed > 0, UI_ICON_CALL_MISSED }, { message, UI_ICON_MESSAGES }, { ui_status.mails > 0, UI_ICON_MAIL },
        { other, UI_ICON_BELL }, { os_update.state == UPDATE_READY, UI_ICON_UPDATE }
    };
    int n = 0;
    for (int i = 0; i < 5; ++i) if (all[i].on) out[n++] = all[i].icon;
    return n;
}

static void choose(void)
{
    *chosen = 0;
    if (list.count) name(chosen, sizeof chosen, &items[list.selected]);
}

static void clear(const struct item *i)
{
    if (i->kind == CALL) phone_records_seen(i->id);
    else if (i->kind == CHAT) talk_mark(talk_by_key(i->n.arg), TALK_UNREAD, false);
    else if (i->kind == POSTED) notice_clear(i->n.key);
    else if (i->kind == GOING) live_end(i->n.tool);
}

static void open_notices(int64_t now)
{
    (void)now;
    list = (struct ui_list){0};
    *chosen = 0;
    banner_until = 0;
}

static enum app_action key(enum handset_key k, int64_t now)
{
    collect();
    if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) return APP_BACK;
    if (!list.count) return APP_IGNORED;
    struct item i = items[list.selected];
    if (ui_list_key(&list, k)) choose();
    else if (k == HS_RIGHT_SOFT && i.kind != ALL) {
        // The next one moves up under the same row.
        *chosen = 0;
        clear(&i);
    } else if (k == HS_OK && i.kind == ALL) {
        for (int n = 0; n < rows; ++n) if (items[n].kind != CALL && items[n].kind != GOING) clear(&items[n]);
        phone_records_seen(0);
        *chosen = 0;
        list.selected = 0;
    } else if (k == HS_CALL && i.kind == CALL && *i.n.arg) calls_dial(i.n.arg, now);
    else if (k == HS_CALL && i.kind == CHAT) calls_chat(talk_by_key(i.n.arg), false, now);
    else if (k == HS_OK || k == HS_RIGHT) {
        if (!*i.n.tool) return APP_IGNORED;
        if (i.kind == CALL || i.kind == POSTED) clear(&i); // A message counts as read once it's on screen.
        app_show(i.n.tool, i.n.arg);
    } else return APP_IGNORED;
    return APP_DRAW;
}

static void row(int i, struct ui_row *out, void *ctx)
{
    static char tag[32];
    const struct item *it = &items[i];
    if (it->kind == ALL) {
        *out = (struct ui_row){ .icon = UI_ICON_DELETE, .text = T("Clear all") };
        return;
    }
    if (it->kind == GOING) snprintf(tag, sizeof tag, "%s", live_old(it->n.tool) ? "" : live_now(it->n.tool)->tag);
    else when_short(tag, sizeof tag, it->n.when, *(const int64_t *)ctx);
    *out = (struct ui_row){ .icon = sign(&it->n), .text = it->n.title, .detail = it->n.text, .tag = tag };
}

static void draw(int64_t now)
{
    collect();
    int64_t today = wall_clock(now);
    if (!list.count) {
        ui_empty(UI_ICON_BELL, "Nothing waiting", NULL);
        ui_keys("Back", NULL, NULL);
        return;
    }
    ui_list_draw(&list, 2, row, &today);
    int kind = items[list.selected].kind;
    ui_keys("Back", kind == ALL ? "Clear all" : *items[list.selected].n.tool ? "Open" : NULL, kind == ALL ? NULL : kind == GOING ? "Hide" : "Clear");
}

const struct app notices_app = { .name = N_("Notices"), .open = open_notices, .key = key, .draw = draw };
