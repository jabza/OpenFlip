// One chat. A line at the left is theirs, at the right mine.
// Only what is in view is read and drawn, outwards from the chosen row.
#include "lang.h"
#include "messages.h"
#include "platform.h"
#include "text.h"
#include "ui.h"
#include "when.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    HIGH = UI_TOP + 6,                       // From here to LOW a row counts as in view
    LEFT = 18, RIGHT = 214, ROOM = 186, GAP = 12,
    LINE = 160,                              // Bytes in one drawn line
    KEPT = 8, PICTURES = 4, APART = 60*60000, LOOK_BACK = 20, SCROLL_LINES = 4, SOUND_W = 104, VOTES_W = 150
};
_Static_assert((int)UI_CLEAR == (int)TALK_CLEAR, "the same colour lets the page through");

#define LOW (page_end - 6)

static int64_t chat;
static bool group, writing;       // Writing: the editor takes the place of the field.
static int page_end = UI_BOTTOM;
static int count;                 // Rows. Row 0 is the field, and the newest message is 1.
static int64_t chosen, fresh;     // Messages by id. The field is 0, and fresh is the first new one.
static int news;
static bool opened;
static int back, top;             // Of the chosen row
static int first, last;           // The oldest and the newest row in view
static int view_top;              // Where the oldest begins

// --- reading ---

static struct { int row, height, width; struct talk_message m; } kept[KEPT];

static void forget(void) { for (int i = 0; i < KEPT; ++i) kept[i].row = -1; }

// Good until KEPT others were read.
static const struct talk_message *message(int i)
{
    struct talk_message *m = &kept[i % KEPT].m;
    if (kept[i % KEPT].row == i) return m;
    if (!i || !talk_message(chat, i - 1, m)) *m = (struct talk_message){0};
    readable(m->text);
    readable(m->quote);
    kept[i % KEPT].row = i;
    kept[i % KEPT].height = kept[i % KEPT].width = 0;
    return m;
}

// Small pictures in the theme's colours. They stay until others need the place.
static struct picture { int64_t id; uint32_t look; unsigned turn; int w, h, used; uint16_t *rgb565; } pictures[PICTURES];

static const uint16_t *picture(const struct talk_message *m)
{
    static int turn;
    uint32_t look = ui_colour(UI_BG) ^ ui_colour(UI_ACCENT);
    struct picture *p = pictures;
    for (int i = 0; i < PICTURES; ++i) {
        if (pictures[i].id == m->id && pictures[i].look == look && pictures[i].w == m->width) {
            p = &pictures[i];
            p->used = ++turn;
            if (p->turn == talk_small_turn()) return p->rgb565;
            break;
        }
        if (pictures[i].used < p->used) p = &pictures[i];
    }
    enum { MOST = TALK_SMALL_W * TALK_SMALL_H };
    p->id = 0;
    if (!p->rgb565 && !(p->rgb565 = malloc(MOST * sizeof *p->rgb565))) return NULL;
    if (!talk_small(m->id, p->rgb565, MOST)) return NULL;
    ui_tint(m->width, m->height, p->rgb565);
    *p = (struct picture){ m->id, look, talk_small_turn(), m->width, m->height, ++turn, p->rgb565 };
    return p->rgb565;
}

static bool mine(const struct talk_message *m) { return m->state != TALK_RECEIVED; }

// A new day or a long pause starts with the time.
static bool dated(int i)
{
    int64_t when = message(i)->when;
    if (when <= 0) return false;
    if (i + 1 == count) return true;
    int64_t before = message(i + 1)->when;
    return when - before > APART || when_days(before, when);
}

// In a group the name goes above the first of several.
static bool named(int i)
{
    if (!group || !i || mine(message(i)) || message(i)->type == TALK_NEWS) return false;
    if (i + 1 == count || dated(i)) return true;
    char from[TALK_NAME];
    COPY(from, message(i)->from);
    return mine(message(i + 1)) || message(i + 1)->type == TALK_NEWS || strcmp(message(i + 1)->from, from);
}

// Only my newest message says how far it got, and each one that failed.
static const char *sign(int i)
{
    static const char *const signs[] = {
        [TALK_SENDING] = N_("Sending"), [TALK_SENT] = N_("Sent"), [TALK_DELIVERED] = N_("Delivered"), [TALK_READ] = N_("Read|by them"),
        [TALK_FAILED] = N_("Not sent")
    };
    enum talk_state state = message(i)->state;
    if (message(i)->type == TALK_CALL) return NULL;
    if (state == TALK_RECEIVED || state == TALK_FAILED || state == TALK_SENDING) return state ? T(signs[state]) : NULL;
    for (int newer = i - 1; newer > 0; --newer) if (mine(message(newer)) || i - newer > LOOK_BACK) return NULL;
    return T(signs[state]);
}

const char *chat_kind(enum talk_type type)
{
    static const char *const kinds[] = {
        [TALK_PHOTO] = N_("Photo"), [TALK_VIDEO] = N_("Video"), [TALK_STICKER] = N_("Sticker"), [TALK_VOICE] = N_("Voice message"),
        [TALK_SOUND] = N_("Sound"), [TALK_FILE] = N_("File"), [TALK_PLACE] = N_("Location"), [TALK_PERSON] = N_("Contact"),
        [TALK_POLL] = N_("Poll"), [TALK_GIF] = "GIF", [TALK_CALL] = N_("Call|noun"), [TALK_DELETED] = N_("Deleted message"),
        [TALK_UNKNOWN] = N_("Can't be shown here")
    };
    return type == TALK_WORDS || type == TALK_NEWS ? "" : T(kinds[type]);
}

const char *chat_hint(enum talk_net net)
{
    return net == TALK_SIGNAL ? T("Signal message") : net == TALK_TELEGRAM ? T("Telegram message") : T("Text message");
}

const char *chat_call(const struct talk_message *m)
{
    static char out[48];
    char time[16];
    bool own = m->state != TALK_RECEIVED;
    if (!own && !m->seconds && m->heard) return T("Declined");
    if (!m->seconds) return own ? m->video ? T("Video call, no answer") : T("Call, no answer") : m->video ? T("Missed video call") : T("Missed call");
    when_length(time, sizeof time, m->seconds);
    snprintf(out, sizeof out, "%s, %s", m->video ? T("Video call") : T("Call|noun"), time);
    return out;
}

void chat_about(char *out, int size, enum talk_type type, const char *text)
{
    bool both = *text && (type == TALK_POLL || type == TALK_PERSON);
    snprintf(out, (size_t)size, "%s%s%s", both ? chat_kind(type) : "", both ? ": " : "", *text ? text : chat_kind(type));
    for (char *s = out; *s; ++s) if (*s == '\n') *s = ' ';
}

void chat_first_name(char *out, int size, const char *name)
{
    text_copy(out, (size_t)size, name);
    char *space = strchr(out, ' ');
    // A number has spaces as well.
    if (space && (*out < '0' || *out > '9') && *out != '+') *space = 0;
}

static void size_text(char *out, int size, int64_t bytes)
{
    if (bytes >= 1000*1000) snprintf(out, (size_t)size, "%.1f MB", (double)bytes/1e6);
    else snprintf(out, (size_t)size, "%d KB", (int)(bytes + 999)/1000);
}

// --- one row, measured and painted by the same steps ---

static bool painting;
static int wide;                  // How far to the right this row goes, from its left edge

static int line_step(enum ui_font font) { return ui_height(font) + 2; }

// Whole lines only, so that none is cut at the edge of the page.
static void put(int x, int y, int w, enum ui_align align, enum ui_font font, enum ui_tone tone, const char *text)
{
    if (painting && y >= UI_TOP && y + ui_height(font) <= page_end) ui_text(x, y, w, align, font, tone, text);
}

static void put_icon(int x, int y, int h, enum ui_icon icon, enum ui_tone tone)
{
    int size = ui_width(UI_SMALL, "M") > 12 ? 16 : 12;
    if (painting && y >= UI_TOP && y + h <= page_end) ui_icon(x, y + (h - size)/2, UI_S, icon, tone);
}

static void put_fill(int x, int y, int w, int h, enum ui_tone tone)
{
    int to = y + h > page_end ? page_end : y + h;
    if (y < UI_TOP) y = UI_TOP;
    if (painting && to > y) ui_fill(x, y, w, to - y, tone);
}

// A thin line, thick as far as it got
static void put_level(int x, int y, int w, int value, int max)
{
    if (value > max) value = max;
    put_fill(x, y + 1, w, 2, UI_LINE);
    put_fill(x, y, max > 0 ? w * value / max : 0, 4, UI_ACCENT);
}

static void reaches(int w) { if (w > wide) wide = w; }

static int lines(int x, int y, int room, enum ui_font font, enum ui_tone tone, const char *text)
{
    for (char line[LINE]; take_line(&text, line, LINE, room, font); y += line_step(font)) {
        if (!painting) reaches(ui_width(font, line) + ROOM - room);
        else if (y >= page_end) break;
        put(x, y, UI_W - x, UI_LEFT, font, tone, line);
    }
    return y;
}

// What somebody wrote. Addresses of web pages in it are underlined, over several lines
// if they don't fit on one.
static int words(int x, int y, const char *text)
{
    struct link found[LINKS_MOST];
    int n = painting ? find_links(text, found) : 0, step = line_step(UI_BODY);
    const char *start = text;
    for (char line[LINE], part[LINE]; n;) {
        int from = (int)(text - start);
        if (y >= page_end || !take_line(&text, line, LINE, ROOM, UI_BODY)) break;
        int size = (int)strlen(line), at = 0, right = x;
        for (int i = 0; i <= n; ++i) {
            // First what stands before this link, then the link
            int a = i < n ? found[i].from - from : size, b = i < n ? found[i].to - from : size;
            if (b <= 0 || at == size) continue;
            a = a < at ? at : a > size ? size : a;
            b = b > size ? size : b;
            snprintf(part, sizeof part, "%.*s", a - at, line + at);
            put(right, y, UI_W - right, UI_LEFT, UI_BODY, UI_INK, part);
            right += ui_width(UI_BODY, part);
            snprintf(part, sizeof part, "%.*s", b - a, line + a);
            int w = ui_width(UI_BODY, part);
            put(right, y, UI_W - right, UI_LEFT, UI_BODY, UI_ACCENT, part);
            if (w && y >= UI_TOP && y + step <= page_end) put_fill(right, y + step - 2, w, 1, UI_ACCENT);
            right += w;
            at = b;
        }
        y += step;
    }
    return lines(x, y, ROOM, UI_BODY, UI_INK, text);
}

// A sign and some words beside it
enum { SIGN = 20 };
static int with_icon(int x, int y, enum ui_icon icon, enum ui_tone tone, const char *text)
{
    put_icon(x, y, ui_height(UI_BODY), icon, tone);
    return lines(x + SIGN, y, ROOM - SIGN, UI_BODY, tone, text);
}

static int lay_picture(const struct talk_message *m, int x, int y)
{
    int w = m->width, h = m->height, from = y < UI_TOP ? UI_TOP : y, to = y + h > page_end ? page_end : y + h;
    const uint16_t *pixels = painting && to > from ? picture(m) : NULL;
    reaches(w);
    if (pixels) {
        ui_image(x, from, w, to - from, pixels + (from - y)*w);
        if (m->type == TALK_VIDEO || m->type == TALK_GIF) {
            char time[16] = "GIF";
            int tall = ui_height(UI_SMALL) + 6, at = y + h - tall;
            if (m->type == TALK_VIDEO) when_length(time, sizeof time, m->seconds);
            put_fill(x, at, SIGN + ui_width(UI_SMALL, time) + 8, tall, UI_BG);
            put_icon(x + 3, at, tall, UI_ICON_PLAY, UI_ACCENT);
            put(x + SIGN, at + 3, 60, UI_LEFT, UI_SMALL, UI_INK, time);
        }
    } else put_fill(x, y, w, h, UI_FIELD);
    y += h + 3;
    if (m->file == TALK_HERE || m->type == TALK_STICKER) return y;
    char size[16], line[64];
    size_text(size, sizeof size, m->bytes);
    snprintf(line, sizeof line, "%s, %s", chat_kind(m->type), size);
    return lines(x, y, ROOM, UI_SMALL, UI_MUTED, m->file == TALK_COMING ? T("Loading") : m->file == TALK_LOST ? T("No longer there") : line);
}

static int lay_sound(const struct talk_message *m, int x, int y)
{
    struct talk_audio a;
    char time[16];
    talk_audio(&a);
    bool on = a.message == m->id && m->id;
    int h = ui_height(UI_BODY), length = m->seconds ? m->seconds*1000 : a.length;
    when_length(time, sizeof time, on ? a.ms/1000 : m->seconds);
    put_icon(x, y, h, on && !a.paused ? UI_ICON_PAUSE : UI_ICON_PLAY, m->heard || mine(m) ? UI_INK : UI_ACCENT);
    put_level(x + SIGN, y + h/2 - 2, SOUND_W, on ? a.ms : 0, length);
    put(x + SIGN + SOUND_W + 8, y, 54, UI_LEFT, UI_BODY, UI_INK, m->file == TALK_COMING ? "..." : time);
    reaches(SIGN + SOUND_W + 8 + ui_width(UI_BODY, time));
    return y + h + 2;
}

static int lay_poll(const struct talk_message *m, int x, int y)
{
    struct talk_poll poll;
    int most = 1;
    y = lines(x, y, ROOM, UI_BOLD, UI_INK, m->text) + 2;
    if (!talk_poll(m->id, &poll)) return y;
    for (int i = 0; i < poll.count; ++i) if (poll.option[i].votes > most) most = poll.option[i].votes;
    for (int i = 0; i < poll.count; ++i) {
        char votes[12];
        snprintf(votes, sizeof votes, "%d", poll.option[i].votes);
        put(x, y, VOTES_W, UI_LEFT, UI_BODY, UI_INK, poll.option[i].text);
        if (poll.option[i].mine) put_icon(x + VOTES_W + 2, y, ui_height(UI_BODY), UI_ICON_CHECK, UI_ACCENT);
        put(x + VOTES_W, y, ROOM - VOTES_W, UI_RIGHT, UI_BODY, UI_INK, votes);
        y += ui_height(UI_BODY) + 1;
        put_level(x, y, ROOM, poll.option[i].votes, most);
        y += 9;
    }
    reaches(ROOM);
    return y;
}

static enum ui_icon call_icon(const struct talk_message *m)
{
    return m->video ? UI_ICON_VIDEO : mine(m) ? UI_ICON_CALL_OUT : m->seconds ? UI_ICON_CALL_IN : UI_ICON_CALL_MISSED;
}

static int lay_body(const struct talk_message *m, int x, int y)
{
    char more[80], size[16];
    switch (m->type) {
    case TALK_PHOTO: case TALK_VIDEO: case TALK_STICKER: case TALK_GIF:
        if (m->once) {
            bool seen = m->file == TALK_LOST;
            snprintf(more, sizeof more, seen ? T("%s, seen") : T("%s, to see once"), chat_kind(m->type));
            return with_icon(x, y, seen ? UI_ICON_HIDDEN : UI_ICON_CAMERA, seen ? UI_MUTED : UI_INK, m->file == TALK_COMING ? T("Loading") : more);
        }
        if (m->width) y = lay_picture(m, x, y);
        else y = with_icon(x, y, UI_ICON_CAMERA, UI_INK, chat_kind(m->type));
        return words(x, y, m->text);
    case TALK_VOICE: case TALK_SOUND:
        return lay_sound(m, x, y);
    case TALK_FILE:
        y = with_icon(x, y, UI_ICON_NOTES, UI_INK, *m->text ? m->text : chat_kind(m->type));
        size_text(size, sizeof size, m->bytes);
        snprintf(more, sizeof more, "%s", m->file == TALK_COMING ? T("Loading") : m->file == TALK_LOST ? T("No longer there") : size);
        return lines(x + SIGN, y, ROOM - SIGN, UI_SMALL, UI_MUTED, more);
    case TALK_PLACE: return with_icon(x, y, UI_ICON_MAP, UI_INK, *m->text ? m->text : chat_kind(m->type));
    case TALK_PERSON: return with_icon(x, y, UI_ICON_PERSON, UI_INK, *m->text ? m->text : chat_kind(m->type));
    case TALK_CALL: return with_icon(x, y, call_icon(m), UI_INK, chat_call(m));
    case TALK_POLL: return lay_poll(m, x, y);
    case TALK_UNKNOWN: return lines(x, y, ROOM, UI_BODY, UI_MUTED, *m->text ? m->text : chat_kind(m->type));
    case TALK_DELETED: return lines(x, y, ROOM, UI_BODY, UI_MUTED, chat_kind(m->type));
    default: return words(x, y, m->text);
    }
}

static int field_height(void) { return writing ? -GAP : ui_height(UI_BODY) + 12; }

static void paint_field(int y)
{
    static char draft[TALK_TEXT];
    int h = field_height();
    if (writing || y + h > page_end || y < UI_TOP) return;
    talk_draft(chat, draft);
    readable(draft);
    struct talk_chat c = {0};
    bool shut = talk_chat(chat, &c) && c.closed;
    if (shut) *draft = 0;
    for (char *s = draft; *s; ++s) if (*s == '\n') *s = ' ';
    bool on = !back;
    if (on) ui_select(8, y, UI_W - 16, h);
    else ui_box(8, y, UI_W - 16, h, UI_LINE);
    ui_text(18, y + 6, UI_W - 36, UI_LEFT, UI_BODY, on ? UI_ON_SELECT : *draft ? UI_INK : UI_MUTED, *draft ? draft : shut ? T("You can't write here") : chat_hint(c.net));
}

// Where the row ends. While measuring, x and y are 0.
static int lay(int i, int x, int y, int64_t today)
{
    const struct talk_message *m = message(i);
    char line[LINE + 32], name[TALK_NAME];
    if (dated(i)) {
        char day[24], time[12];
        when_day(day, sizeof day, message(i)->when, today);
        when_time(time, sizeof time, message(i)->when);
        snprintf(line, sizeof line, "%s %s", day, time);
        put(0, y, UI_W, UI_CENTRE, UI_SMALL, UI_MUTED, line);
        y += ui_height(UI_SMALL) + 6;
    }
    m = message(i);
    if (m->id == fresh && fresh) {
        int w = ui_width(UI_SMALL, T("New")), at = y + ui_height(UI_SMALL)/2;
        put_fill(LEFT, at, (UI_W - w)/2 - 8 - LEFT, 1, UI_ACCENT);
        put_fill((UI_W + w)/2 + 8, at, RIGHT - (UI_W + w)/2 - 8, 1, UI_ACCENT);
        put(0, y, UI_W, UI_CENTRE, UI_SMALL, UI_ACCENT, T("New"));
        y += ui_height(UI_SMALL) + 6;
    }
    if (m->type == TALK_NEWS) {
        for (const char *text = m->text; take_line(&text, line, LINE, ROOM, UI_SMALL); y += line_step(UI_SMALL))
            put(0, y, UI_W, UI_CENTRE, UI_SMALL, i == back ? UI_ACCENT : UI_MUTED, line);
        return y;
    }
    int from = y;
    if (named(i)) {
        m = message(i);
        y = lines(x, y, ROOM, UI_SMALL, UI_ACCENT, m->from);
    }
    m = message(i);
    if (m->forwarded) y = lines(x, y, ROOM, UI_SMALL, UI_MUTED, T("Forwarded"));
    if (*m->quote_from) {
        chat_first_name(name, sizeof name, m->quote_from);
        char said[TALK_START + 24];
        chat_about(said, sizeof said, m->quote_type, m->quote);
        snprintf(line, sizeof line, "%s: %s", name, said);
        int w = ui_width(UI_SMALL, line);
        if (w > ROOM - 8) w = ROOM - 8;
        put_fill(x, y, 2, ui_height(UI_SMALL), UI_ACCENT);
        put(x + 8, y, w, UI_LEFT, UI_SMALL, UI_MUTED, line);
        reaches(w + 8);
        y += ui_height(UI_SMALL) + 5;
    }
    y = lay_body(m, x, y);
    // What was done with it
    const char *how = sign(i);
    m = message(i);
    *line = 0;
    if (*m->reactions) {
        if (m->reacted > 1) snprintf(line, sizeof line, "%s %d", m->reactions, m->reacted);
        else snprintf(line, sizeof line, "%s", m->reactions);
    }
    size_t n = strlen(line);
    if (m->edited && m->type != TALK_DELETED) n += (size_t)snprintf(line + n, sizeof line - n, "%s%s", n ? "  " : "", T("Edited"));
    if (how) snprintf(line + n, sizeof line - n, "%s%s", n ? "  " : "", how);
    if (*line || m->starred) {
        int w = ui_width(UI_SMALL, line), all = w + (m->starred ? SIGN : 0), at = mine(m) && painting ? RIGHT - all : x;
        if (m->starred) put_icon(at, y, ui_height(UI_SMALL), UI_ICON_STAR, UI_ACCENT);
        put(at + all - w, y, w + 1, UI_LEFT, UI_SMALL, m->state == TALK_FAILED ? UI_ALERT : UI_MUTED, line);
        reaches(all);
        y += ui_height(UI_SMALL) + 2;
    }
    int thick = i == back ? 4 : 2;
    put_fill(mine(m) ? RIGHT + 6 : LEFT - 6 - thick, from, thick, y - from, i == back ? UI_ACCENT : UI_LINE);
    return y;
}

static int height(int i)
{
    if (!i) return field_height();
    message(i);
    if (kept[i % KEPT].height) return kept[i % KEPT].height;
    wide = 0;
    int h = lay(i, 0, 0, 0), w = wide;
    message(i); // The signs may have looked far back.
    kept[i % KEPT].width = w;
    return kept[i % KEPT].height = h;
}

// --- what is in view ---

static int64_t id_of(int i) { return i ? message(i)->id : 0; }

// From the chosen row both ways, until the page is full.
static void spread(void)
{
    int bottom = top + height(back);
    first = last = back;
    while (bottom < LOW && last) bottom += GAP + height(--last);
    // No gap below the field, and none above the oldest.
    if (bottom < LOW) {
        top += LOW - bottom;
        bottom = LOW;
    }
    view_top = top;
    while (view_top > HIGH && first + 1 < count) view_top -= GAP + height(++first);
    if (view_top > HIGH) {
        top -= view_top - HIGH;
        bottom -= view_top - HIGH;
        view_top = HIGH;
        while (bottom < LOW && last) bottom += GAP + height(--last);
    }
}

// Others may have come or gone since the last time.
static void arrange(void)
{
    forget();
    count = talk_message_count(chat) + 1;
    if (chosen) {
        int was = back, at = talk_message_back(chat, chosen);
        back = at < 0 ? was < count ? was : count - 1 : at + 1;
        chosen = id_of(back);
    } else back = 0;
    int room = LOW - height(back);
    if (!back || opened || top > LOW - line_step(UI_BODY) || top + height(back) < HIGH + line_step(UI_BODY))
        top = room > HIGH && !(opened && back) ? room : HIGH;
    spread();
    // What is new starts at the top if it doesn't all fit above the field.
    int new = opened && fresh && !back ? talk_message_back(chat, fresh) + 1 : 0;
    opened = false;
    if (new && (first < new || (first == new && view_top < HIGH))) {
        back = new;
        chosen = fresh;
        top = HIGH;
        spread();
    }
}

void chat_open(int64_t id, int64_t at)
{
    struct talk_chat c = {0};
    struct talk_message m;
    talk_chat(id, &c);
    chat = id;
    group = c.group;
    news = c.unread;
    fresh = news && talk_message(chat, news - 1, &m) ? m.id : 0;
    chosen = at;
    // Nothing can be done in the field of one where the owner can't write.
    if (!at && c.closed) chosen = fresh ? fresh : talk_message(chat, 0, &m) ? m.id : 0;
    opened = true;
}

void chat_close(void)
{
    for (int i = 0; i < PICTURES; ++i) free(pictures[i].rgb565);
    memset(pictures, 0, sizeof pictures);
}

void chat_end(void)
{
    chosen = fresh = 0;
    back = 0;
}

bool chat_chosen(struct talk_message *out)
{
    arrange();
    if (back) *out = *message(back);
    return back;
}

// Shows all of the next row. One that is taller than the page is scrolled
// through first, a few lines at a time so that the eye can follow.
bool chat_scroll(enum handset_key key)
{
    bool up = key == HS_UP;
    if (!up && key != HS_DOWN) return false;
    arrange();
    int hidden = up ? HIGH - top : top + height(back) - LOW;
    if (hidden <= 0) {
        if (up ? back + 1 == count : !back) return false;
        if (up) {
            top -= GAP + height(++back);
            hidden = HIGH - top;
        } else {
            top += GAP + height(back--);
            hidden = top + height(back) - LOW;
        }
        chosen = id_of(back);
    }
    int step = SCROLL_LINES * line_step(UI_BODY);
    if (hidden > step && height(back) > LOW - HIGH) hidden = step;
    if (hidden > 0) top += up ? hidden : -hidden;
    return true;
}

// --- drawing ---

// How far along, counted in rows. Measuring all of them would take too long.
static void draw_bar(int bottom)
{
    int page = page_end - UI_TOP, unit = 100;
    int from = (count - 1 - first)*unit, to = (count - last)*unit;
    if (view_top < HIGH) from += (HIGH - view_top)*unit / height(first);
    if (bottom > LOW) to -= (bottom - LOW)*unit / height(last);
    if (!from && to == count*unit) return;
    int size = page*(to - from) / (count*unit);
    if (size < 8) size = 8;
    ui_fill(UI_W - 4, UI_TOP, 1, page, UI_LINE);
    ui_fill(UI_W - 5, UI_TOP + (page - size)*from / (count*unit - to + from), 3, size, UI_ACCENT);
}

void chat_draw(int64_t now, int end, bool typing)
{
    page_end = end;
    writing = typing;
    arrange();
    int y = view_top;
    for (int i = first; i >= last; --i) {
        int h = height(i), w = kept[i % KEPT].width;
        painting = true;
        if (i) lay(i, mine(message(i)) ? RIGHT - w : LEFT, y, wall_clock(now));
        else paint_field(y);
        painting = false;
        y += h + GAP;
    }
    draw_bar(y - GAP);
    // Read once the newest one is on screen
    if (last <= 1) talk_open(chat);
    page_end = UI_BOTTOM;
    writing = false;
}
