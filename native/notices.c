#include "notices.h"
#include "app.h"
#include "calls.h"
#include "os.h"
#include "phone/phone.h"
#include "platform.h"
#include "settings.h"
#include "text.h"
#include "when.h"
#include <stdio.h>
#include <string.h>

enum { KEPT = 20, ROWS = 64, BANNER_MS = 5000, LOW = 15 };

// --- what other tools posted ---
static struct notice kept[KEPT]; // Oldest first
static int count = -1;
static struct notice banner;
static int64_t banner_until;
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

// --- what the phone reports ---
void notices_read(const char *number)
{
    load();
    for (int i = count; i--;)
        if (!strcmp(kept[i].tool, "messages") && phone_same_number(kept[i].arg, number)) notice_clear(kept[i].key);
    if (!strcmp(banner.tool, "messages") && phone_same_number(banner.arg, number)) banner_until = 0;
}

bool notices_tick(const struct phone *s, int64_t now)
{
    bool changed = false;
    struct phone_event e;
    while (phone_event(&e)) {
        struct notice n = {0};
        COPY(n.title, *e.name ? e.name : *e.number ? e.number : "Private number");
        COPY(n.arg, e.number);
        if (e.kind == PHONE_SMS_ARRIVED) {
            COPY(n.tool, "messages");
            COPY(n.text, e.text);
            if (!s->call) alert_play(ALERT_MESSAGE);
            show(&n);
        } else if (e.kind == PHONE_CALL_MISSED) {
            COPY(n.tool, "recents");
            COPY(n.text, "Missed call");
            show(&n);
        } else {
            COPY(n.tool, "messages");
            snprintf(n.key, sizeof n.key, "unsent%.17s", e.number);
            COPY(n.text, "Message not sent");
            n.when = wall_clock(now);
            notice_post(&n);
        }
        changed = true;
    }
    // Once per discharge. It goes by itself when the charger is in.
    static bool low;
    const struct power_snapshot *p = &s->power;
    bool charging = p->usb_online == 1 || p->status == POWER_CHARGING;
    if (charging && low) {
        low = false;
        notice_clear("battery");
        changed = true;
    } else if (!low && !charging && p->capacity >= 0 && p->capacity <= LOW && p->present != 0) {
        low = changed = true;
        struct notice n = { .key = "battery", .title = "Battery low", .text = "Plug in the charger soon.", .when = wall_clock(now) };
        notice_post(&n);
    }
    if (banner_until && now >= banner_until) {
        banner_until = 0;
        changed = true;
    }
    return changed;
}

int64_t notices_due(int64_t now) { return banner_until > now ? banner_until : APP_IDLE; }

void notices_hide(void) { banner_until = 0; }

bool notices_news(void)
{
    bool was = news;
    news = false;
    return was;
}

static enum ui_icon sign(const struct notice *n)
{
    if (!strcmp(n->tool, "recents")) return UI_ICON_CALL_MISSED;
    if (!strcmp(n->key, "battery")) return UI_ICON_BATTERY;
    const struct tool *t = *n->tool ? tool_at(tool_find(n->tool)) : NULL;
    return !strcmp(n->tool, "messages") ? UI_ICON_MESSAGES : t ? t->icon : UI_ICON_BELL;
}

bool notices_banner(const struct phone *s, int y, int h, int64_t now)
{
    if (now >= banner_until) return false;
    // A locked or closed phone may lie on a table, so it doesn't show the text.
    bool open = !s->closed && !s->locked;
    bool named = open || setting(s->closed ? SET_cover_names : SET_lock_notices);
    bool person = !strcmp(banner.tool, "messages") || !strcmp(banner.tool, "recents");
    char line[sizeof banner.title + sizeof banner.text + 2];
    if (person && !named) COPY(line, !strcmp(banner.tool, "recents") ? "Missed call" : "New message");
    else if (open && *banner.text) snprintf(line, sizeof line, "%s: %s", banner.title, banner.text);
    else COPY(line, banner.title);
    ui_fill(0, y, UI_W, h, UI_BG);
    ui_fill(0, y, UI_W, 1, UI_LINE);
    ui_icon(UI_PAD, y + (h - 24)/2, UI_M, sign(&banner), UI_ACCENT);
    ui_text(UI_PAD + 32, y + (h - ui_height(UI_SMALL))/2 + 1, UI_W - 2*UI_PAD - 32, UI_LEFT, UI_SMALL, UI_INK, line);
    return true;
}

// --- the list ---
static struct item {
    enum { CALL, TEXT, POSTED, ALL } kind;
    int64_t id;               // The newest missed call from this number
    int times;
    struct notice n;
} items[ROWS + 1];
static int rows;
static struct ui_list list;
static char chosen[32];       // Kept while others arrive above it

static void name(char *out, int size, const struct item *i) { snprintf(out, size, "%d%.24s", i->kind, i->kind == POSTED ? i->n.key : i->n.arg); }

static struct item *add(int kind, int64_t when)
{
    if (rows == ROWS) return NULL;
    // Newest first
    int at = rows++;
    while (at && items[at-1].n.when < when) { items[at] = items[at-1]; --at; }
    items[at] = (struct item){ .kind = kind, .times = 1, .n.when = when };
    return &items[at];
}

static void collect(void)
{
    rows = 0;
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
            COPY(same->n.title, *calls[i].name ? calls[i].name : *calls[i].number ? calls[i].number : "Private number");
            COPY(same->n.arg, calls[i].number);
            COPY(same->n.tool, "recents");
        }
    struct conversation talks[10];
    waiting = phone_unread();
    for (int first = 0, n; waiting > 0 && (n = phone_conversations(first, talks, 10)) > 0; first += n)
        for (int i = 0; i < n; ++i) {
            if (!talks[i].unread) continue;
            waiting -= talks[i].unread;
            struct item *t = add(TEXT, talks[i].when);
            if (!t) break;
            t->times = talks[i].unread;
            COPY(t->n.title, *talks[i].name ? talks[i].name : talks[i].number);
            // A draft hides the text that it answers.
            COPY(t->n.text, talks[i].draft || !*talks[i].text ? "New message" : talks[i].text);
            COPY(t->n.arg, talks[i].number);
            COPY(t->n.tool, "messages");
        }
    load();
    for (int i = 0; i < count; ++i) {
        struct item *p = add(POSTED, kept[i].when);
        if (p) p->n = kept[i];
    }
    for (int i = 0; i < rows; ++i) if (items[i].kind == CALL) {
        if (items[i].times == 1) COPY(items[i].n.text, "Missed call");
        else snprintf(items[i].n.text, sizeof items->n.text, "%d missed calls", items[i].times);
    }
    list.count = rows;
    if (rows > 1) items[list.count++] = (struct item){ .kind = ALL };
    for (int i = 0; i < list.count; ++i) {
        char each[sizeof chosen];
        name(each, sizeof each, &items[i]);
        if (!strcmp(each, chosen)) list.selected = i;
    }
    if (list.selected >= list.count) list.selected = list.count ? list.count - 1 : 0;
}

static void choose(void)
{
    *chosen = 0;
    if (list.count) name(chosen, sizeof chosen, &items[list.selected]);
}

static void clear(const struct item *i)
{
    if (i->kind == CALL) phone_records_seen(i->id);
    else if (i->kind == TEXT) phone_conversation_read(i->n.arg);
    else if (i->kind == POSTED) notice_clear(i->n.key);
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
        for (int n = 0; n < rows; ++n) if (items[n].kind != CALL) clear(&items[n]);
        phone_records_seen(0);
        *chosen = 0;
        list.selected = 0;
    } else if (k == HS_CALL && *i.n.arg && i.kind != POSTED) calls_dial(i.n.arg, now);
    else if (k == HS_OK || k == HS_RIGHT) {
        if (!*i.n.tool) return APP_IGNORED;
        if (i.kind != TEXT) clear(&i); // A text counts as read once it's on screen.
        app_show(i.n.tool, i.n.arg);
    } else return APP_IGNORED;
    return APP_DRAW;
}

static void row(int i, struct ui_row *out, void *ctx)
{
    static char tag[20];
    const struct item *it = &items[i];
    if (it->kind == ALL) {
        *out = (struct ui_row){ .icon = UI_ICON_DELETE, .text = "Clear all" };
        return;
    }
    when_short(tag, sizeof tag, it->n.when, *(const int64_t *)ctx);
    *out = (struct ui_row){ .icon = sign(&it->n), .text = it->n.title, .detail = it->n.text, .tag = tag };
}

static void draw(int64_t now)
{
    collect();
    int64_t today = wall_clock(now);
    if (!list.count) {
        ui_empty(UI_ICON_BELL, "Nothing waiting", "Missed calls, messages and reminders show up here.");
        ui_keys("Back", NULL, NULL);
        return;
    }
    ui_list_draw(&list, 2, row, &today);
    bool all = items[list.selected].kind == ALL;
    ui_keys("Back", all ? "Clear" : *items[list.selected].n.tool ? "Open" : NULL, all ? NULL : "Clear");
}

const struct app notices_app = { .name = "Notices", .open = open_notices, .key = key, .draw = draw };
