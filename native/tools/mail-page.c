// A mail on the screen. Its lines are found once and then only drawn, so that a
// long one scrolls as fast as a short one.
#include "lang.h"
#include "mail-tool.h"
#include "messages.h"
#include "platform.h"
#include "text.h"
#include "ui.h"
#include "when.h"
#include <stdio.h>
#include <string.h>

enum { LINES = 6000, W = UI_W - 2*UI_PAD - 4, STEP = 4, GAP = 6, LINE = 200 };
enum kind { SUBJECT, FROM, TO, INVITE, ATTACHED, RULE, TEXT, QUOTE, EMPTY, STATE };
struct line { uint32_t at; uint16_t size; uint8_t kind; };

static struct mail mail;
static bool there;
static char text[MAIL_READ];
static struct line lines[LINES];
static int count, top, chosen;      // Lines. Chosen is -1 while the text is read.
static enum mail_part had;          // What the lines were made from
static int seen_height;             // Changes with the theme and its size

// --- lines ---

static int widths[2][128];
static int width_of(enum ui_font font, const char *c)
{
    unsigned char first = (unsigned char)*c;
    return first < 128 && !c[1] ? widths[font == UI_BOLD][first] : ui_width(font, c);
}
static void measure(void)
{
    for (int c = ' '; c < 127; ++c) {
        // Two of them, so that a part of a pixel counts.
        char two[3] = { (char)c, (char)c };
        widths[0][c] = (ui_width(UI_BODY, two) + 1) / 2;
        widths[1][c] = (ui_width(UI_BOLD, two) + 1) / 2;
    }
}

static void add(enum kind kind, int at, int size)
{
    if (count < LINES) lines[count++] = (struct line){ (uint32_t)at, (uint16_t)size, kind };
}

// Breaks at a space, or inside a word that is longer than a line.
static void wrap(const char *s, enum kind kind, enum ui_font font)
{
    const char *start = s;
    while (*s) {
        int n = 0, space = 0, width = 0;
        while (s[n] && s[n] != '\n') {
            char c[5] = { s[n] };
            int size = 1;
            while (size < 4 && (s[n + size] & 0xc0) == 0x80) { c[size] = s[n + size]; ++size; }
            width += width_of(font, c);
            if ((width > W && *c != ' ') || n + size >= LINE) {
                if (space) n = space;
                break;
            }
            n += size;
            if (*c == ' ') space = n;
        }
        bool end = s[n] == '\n';
        enum kind as = kind == TEXT && *s == '>' ? QUOTE : kind;
        add(n ? as : EMPTY, (int)(s - start), n);
        s += n + end;
    }
}

static void build(void)
{
    measure();
    count = 0;
    wrap(*mail.subject ? mail.subject : T("No subject"), SUBJECT, UI_BOLD);
    add(FROM, 0, 0);
    if (mail.many || mail.folder == MAIL_SENT) add(TO, 0, 0);
    if (mail.invite.any) add(INVITE, 0, 0);
    for (int i = 0; i < mail.files; ++i) add(ATTACHED, i, 0);
    add(RULE, 0, 0);
    had = mail.text_is;
    if (had != MAIL_HERE) add(STATE, 0, 0);
    else {
        mail_text(mail.id, text, sizeof text);
        readable(text);
        for (char *s = text; *s; ++s) if (*s == '\t') *s = ' ';
        wrap(text, TEXT, UI_BODY);
    }
    seen_height = ui_height(UI_BODY);
}

static int height(int i)
{
    switch (lines[i].kind) {
    case SUBJECT: return ui_height(UI_BOLD) + 1;
    case FROM: case TO: return ui_height(UI_SMALL) + 5;
    case INVITE: case ATTACHED: return ui_height(UI_BODY) + 12;
    case RULE: return GAP + 5;
    case EMPTY: return ui_height(UI_BODY) / 2;
    default: return ui_height(UI_BODY) + 2;
    }
}

// The line behind the last one that fits below this one.
static int end_of(int from)
{
    int y = UI_TOP + GAP, i = from;
    while (i < count && y + height(i) <= UI_BOTTOM - 2) y += height(i++);
    return i;
}
static bool row(int i) { return i >= 0 && i < count && (lines[i].kind == INVITE || lines[i].kind == ATTACHED); }

// Where a line from before is now, or the line that its first letter is in.
static int line_of(const struct line *was)
{
    int found = 0;
    enum kind kind = was->kind < TEXT ? was->kind : TEXT;
    for (int i = 0; i < count; ++i) if ((lines[i].kind < TEXT ? lines[i].kind : TEXT) == kind && lines[i].at <= was->at) found = i;
    return found;
}

// --- the page ---

static void refresh(void)
{
    there = mail_get(mail.id, &mail);
    if (!there || (had == mail.text_is && seen_height == ui_height(UI_BODY))) return;
    // The text is here, or has another size and other lines. The same file stays
    // chosen, and the same words at the top.
    struct line first = lines[top], on = lines[chosen < 0 ? 0 : chosen];
    build();
    top = line_of(&first);
    if (chosen >= 0) chosen = line_of(&on);
    while (chosen >= 0 && chosen >= end_of(top)) ++top;
}

void mail_page_open(int64_t id)
{
    memset(&mail, 0, sizeof mail);
    there = mail_get(id, &mail);
    top = count = 0;
    chosen = -1;
    if (!there) return;
    build();
    for (int i = count; i--;) if (row(i)) chosen = i;
}

const struct mail *mail_page(void) { return there ? &mail : NULL; }
int mail_page_chosen(void)
{
    return chosen < 0 || chosen >= count ? MAIL_ROW_NONE : lines[chosen].kind == INVITE ? MAIL_ROW_INVITE : (int)lines[chosen].at;
}

bool mail_page_key(enum handset_key key)
{
    int was_top = top, was = chosen;
    if (key == HS_DOWN) {
        if (chosen >= 0 && row(chosen + 1)) ++chosen;
        else {
            chosen = -1;
            for (int i = 0; i < STEP && end_of(top) < count; ++i) ++top;
        }
        // More files than the screen has room for
        while (chosen >= 0 && chosen >= end_of(top)) ++top;
    } else if (key == HS_UP) {
        if (chosen >= 0) {
            if (row(chosen - 1)) --chosen;
            else if (top) top = 0;
        } else if (top) top = top > STEP ? top - STEP : 0;
        if (chosen < 0 && was_top == top) for (int i = 0; i < count; ++i) if (row(i)) chosen = i;
        while (chosen >= 0 && chosen < top) --top;
    } else return false;
    return top != was_top || chosen != was;
}

void mail_when(char date[40], char time[40], int64_t start, int64_t end, bool all_day)
{
    struct tm t = when_date(when_today(start));
    when_date_text(date, 40, WHEN_DAY, &t);
    if (all_day) snprintf(time, 40, "%s", T("All day"));
    else {
        char from[16], to[16];
        when_time(from, sizeof from, start);
        when_time(to, sizeof to, end);
        if (end > start) snprintf(time, 40, "%s \u2013 %s", from, to);
        else snprintf(time, 40, "%s", from);
    }
}

static void size_text(char *out, int size, int64_t bytes)
{
    if (bytes < 1000000) snprintf(out, (size_t)size, "%d KB", bytes < 1000 ? 1 : (int)(bytes / 1000));
    else snprintf(out, (size_t)size, "%d.%d MB", (int)(bytes / 1000000), (int)(bytes / 100000 % 10));
}

static void draw_row(int i, int y)
{
    int h = height(i), x = UI_PAD, mid = y + (h - ui_height(UI_BODY)) / 2;
    bool on = i == chosen;
    enum ui_tone ink = on ? UI_ON_SELECT : UI_INK, soft = on ? UI_ON_SELECT : UI_MUTED;
    char tag[40] = "", date[40], time[40];
    struct mail_file f = {0};
    const char *name = f.name;
    if (on) ui_select(4, y, UI_W - 8 - 5, h);
    if (lines[i].kind == INVITE) {
        mail_when(date, time, mail.invite.start, mail.invite.end, mail.invite.all_day);
        if (!mail.invite.all_day) when_time(time, sizeof time, mail.invite.start); // The end is on its own page.
        name = date;
        static const char *const replies[] = { [MAIL_YES] = N_("Accepted"), [MAIL_MAYBE] = N_("Maybe|reply"), [MAIL_NO] = N_("Declined") };
        snprintf(tag, sizeof tag, "%s", mail.invite.cancelled ? T("Cancelled") : mail.invite.reply ? T(replies[mail.invite.reply]) : time);
    } else if (mail_file(mail.id, (int)lines[i].at, &f)) {
        if (f.is == MAIL_COMING) snprintf(tag, sizeof tag, "%d%%", f.percent);
        else if (f.is == MAIL_GONE) snprintf(tag, sizeof tag, "%s", T("Failed"));
        else size_text(tag, sizeof tag, f.size);
    }
    ui_icon(x, y + (h - 24) / 2, UI_M, lines[i].kind == INVITE ? UI_ICON_CALENDAR : UI_ICON_ATTACHMENT, ink);
    int w = ui_width(UI_SMALL, tag), edge = UI_W - UI_PAD - 5;
    ui_text(edge - w, y + (h - ui_height(UI_SMALL)) / 2, w + 1, UI_RIGHT, UI_SMALL, soft, tag);
    ui_text(x + 32, mid, edge - w - 8 - x - 32, UI_LEFT, on ? UI_BOLD : UI_BODY, ink, name);
}

void mail_page_draw(int64_t now)
{
    refresh();
    if (!there) {
        ui_empty(UI_ICON_MAIL, "This mail is gone", NULL);
        return;
    }
    int y = UI_TOP + GAP, end = end_of(top);
    for (int i = top; i < end; ++i) {
        const struct line *l = &lines[i];
        char part[LINE + 8], tag[24];
        enum kind kind = l->kind;
        if (kind == SUBJECT || kind == TEXT || kind == QUOTE) {
            const char *from = kind != SUBJECT ? text : *mail.subject ? mail.subject : T("No subject");
            memcpy(part, from + l->at, l->size);
            int size = l->size;
            while (size && part[size - 1] == ' ') --size; // Or the kit would cut the line
            part[size] = 0;
            ui_text(UI_PAD, y, W + 6, UI_LEFT, kind == SUBJECT ? UI_BOLD : UI_BODY, kind == QUOTE ? UI_MUTED : UI_INK, part);
        } else if (kind == FROM) {
            when_short(tag, sizeof tag, mail.when, wall_clock(now));
            int w = ui_width(UI_SMALL, tag);
            ui_text(UI_PAD, y + 3, W - w - 8, UI_LEFT, UI_SMALL, UI_ACCENT, *mail.name ? mail.name : mail.address);
            ui_text(UI_PAD + W - w, y + 3, w + 1, UI_RIGHT, UI_SMALL, UI_MUTED, tag);
        } else if (kind == TO) {
            snprintf(part, sizeof part, T("To %.120s"), mail_recipients(mail.to));
            ui_text(UI_PAD, y, W, UI_LEFT, UI_SMALL, UI_MUTED, part);
        } else if (kind == RULE) ui_fill(UI_PAD, y + 4, W, 1, UI_LINE);
        else if (kind == STATE)
            ui_text(UI_PAD, y, W, UI_LEFT, UI_BODY, UI_MUTED, mail.text_is == MAIL_GONE ? T("The text didn't come. Try again later.") : T("Loading"));
        else if (kind != EMPTY) draw_row(i, y);
        y += height(i);
    }
    if (top || end < count) { // As in the lists
        int h = UI_BOTTOM - UI_TOP, size = h * (end - top) / count;
        if (size < 12) size = 12;
        int last = count - (end - top);
        ui_fill(UI_W - 4, UI_TOP, 1, h, UI_LINE);
        ui_fill(UI_W - 5, UI_TOP + (last > 0 ? (h - size) * top / last : 0), 3, size, UI_ACCENT);
    }
}
