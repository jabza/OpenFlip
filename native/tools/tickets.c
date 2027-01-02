// Tickets: the PDF files on the phone with a code in them, each as a pass: where it goes and when above its code, which is
// as wide as the screen. Then what else the eTicket says, and the file itself one key away. A page drawn as wide as the
// screen leaves a ticket's code too small for a gate.
#include "files-tool.h"
#include "lang.h"
#include "os.h"
#include "platform.h"
#include "text.h"
#include "ticket.h"
#include "track.h"
#include "when.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

enum { FILES = 64, PAGES_TRIED = 4, WAYS = 2, LIT_MS = 5*60000, FAILED = -1, HEAD = UI_BOTTOM - UI_W };

// What each file that was looked through has, as that takes the phone a while: the pages with a code and their journeys,
// one there and one back. Tickets of others who travel along come after the first. Without a journey `from` is empty.
struct way { char from[4], to[4]; int16_t page, leave; struct trip trip; }; // trip has the day, and its trains if it's only for these
static struct {
    uint32_t kept;                        // 0 if nothing was kept yet
    struct known { uint32_t file; int32_t ways; struct way way[WAYS]; } file[FILES];
} known;
static struct known fresh;                // The one that's being looked through

static enum { LIST, CODE, MORE, REMOVE } page;
static struct ui_list list;
static struct row { int file; const struct way *is; } rows[FILES * WAYS]; // Places in the list of files
static uint32_t around[FILES];            // The files that count: the newest PDF files there are
static int arounds, unknown;              // unknown is the next to look through, or -1
static char chosen[MEDIA_PATH];
static int chosen_page;
static struct media_part part;
static int64_t since, lit_until;
static int first, good, way;              // pages. good is the last one that showed a code
static struct ticket was_read, ticket;    // What the page `read_page` says, and what belongs to the code on the screen
static int read_page;
static bool there;                        // A code is on the screen

// --- which files have one ---

static uint32_t mark(const struct media_file *f)
{
    uint32_t n = 2166136261u;
    for (const char *c = f->path; *c; ++c) n = (n ^ (uint8_t)*c) * 16777619u;
    n = (n ^ (uint32_t)f->size) * 16777619u;
    n = (n ^ (uint32_t)(f->when / 1000)) * 16777619u;
    return n ? n : 1;
}

static const struct known *known_of(uint32_t file)
{
    for (int i = 0; i < FILES; ++i) if (known.file[i].file == file) return &known.file[i];
    return NULL;
}

static bool counts(uint32_t file)
{
    for (int i = 0; i < arounds; ++i) if (around[i] == file) return true;
    return false;
}

// In the place of a file that is gone. There always is one, as this file has none yet.
static void learn(uint32_t file)
{
    struct known *k = known.file;
    while (k < known.file + FILES - 1 && counts(k->file)) ++k;
    known.kept = 1;
    *k = fresh;
    k->file = file;
    fresh = (struct known){0};
    if (k->ways == FAILED) return;
    store_save("tickets", &known, sizeof known);
    track_learnt();
}

// The trains that the ticket names, if their stations are known
static struct trip trip_of(const struct ticket *t)
{
    struct trip trip = { .day = t->day };
    int last = 0;
    for (int i = 0; i < t->trains && t->day; ++i) {
        struct leg *l = &trip.leg[i];
        char from[STATION_CODE], to[STATION_CODE];
        if (!station_code(t->train[i].from, from)) COPY(from, i ? "" : t->from);
        if (!station_code(t->train[i].to, to)) COPY(to, i + 1 < t->trains ? "" : t->to);
        if (!*from || !*to) return (struct trip){ .day = t->day };
        COPY(l->from, from);
        COPY(l->to, to);
        int leave = t->train[i].leave, arrive = t->train[i].arrive;
        while (leave < last) leave += 24*60;
        while (arrive < leave) arrive += 24*60;
        l->leave = (int16_t)leave;
        l->arrive = (int16_t)(last = arrive);
        trip.legs = i + 1;
    }
    return trip;
}

static void note(int number, const struct ticket *t)
{
    struct way w = { .page = (int16_t)number, .leave = -1 };
    if (t) {
        COPY(w.from, t->from);
        COPY(w.to, t->to);
        w.leave = (int16_t)t->leave;
        w.trip = trip_of(t);
    }
    for (int i = 0; i < fresh.ways; ++i) {
        const struct way *b = &fresh.way[i];
        if (!t || (!strcmp(b->from, w.from) && !strcmp(b->to, w.to) && b->trip.day == w.trip.day && b->leave == w.leave)) return;
    }
    if (fresh.ways < WAYS) fresh.way[fresh.ways++] = w;
}

static void load(void)
{
    if (known.kept || store_load("tickets", &known, sizeof known) == sizeof known) return;
    memset(&known, 0, sizeof known);
    known.kept = 1;
}

bool tickets_next(struct trip *out, int64_t wall)
{
    load();
    out->legs = 0;
    for (int i = 0; i < FILES; ++i)
        for (int k = 0; k < known.file[i].ways; ++k) {
            const struct trip *t = &known.file[i].way[k].trip;
            if (t->legs && track_end(t) > wall && (!out->legs || track_start(t) < track_start(out))) *out = *t;
        }
    return out->legs;
}

// The next journey first, then those without a date, and the last ones at the end.
static bool sooner(const struct way *a, const struct way *b, int today)
{
    int day_a = a->trip.day, day_b = b->trip.day;
    int group_a = !day_a ? 1 : day_a < today ? 2 : 0, group_b = !day_b ? 1 : day_b < today ? 2 : 0;
    if (group_a != group_b || group_a == 1) return group_a < group_b;
    int days = day_a - day_b ? day_a - day_b : a->leave - b->leave;
    return group_a ? days > 0 : days < 0;
}

static void choose(void)
{
    COPY(chosen, list.count ? media_file(rows[list.selected].file)->path : "");
    chosen_page = list.count ? rows[list.selected].is->page : 0;
}

static void follow(int today)
{
    if (media_listed() != MEDIA_DOCUMENT) media_list(MEDIA_DOCUMENT);
    list.count = arounds = 0;
    unknown = -1;
    for (int i = 0; i < media_count() && arounds < FILES; ++i) {
        const struct media_file *f = media_file(i);
        const char *dot = strrchr(f->name, '.');
        if (!dot || strcasecmp(dot, ".pdf")) continue;
        const struct known *k = known_of(around[arounds++] = mark(f));
        if (!k && unknown < 0) unknown = i;
        for (int n = 0; k && n < k->ways; ++n) {
            int at = list.count++;
            for (; at && sooner(&k->way[n], rows[at - 1].is, today); --at) rows[at] = rows[at - 1];
            rows[at] = (struct row){ i, &k->way[n] };
        }
    }
    for (int i = 0; i < list.count; ++i)
        if (rows[i].is->page == chosen_page && !strcmp(media_file(rows[i].file)->path, chosen)) list.selected = i;
    if (list.selected >= list.count) list.selected = list.count ? list.count - 1 : 0;
    choose();
}

static void want(const char *path, int number)
{
    part = (struct media_part){ .page = number, .zoom = 1, .w = UI_W, .h = UI_W, .code = true };
    COPY(part.path, path);
}

static void ask(bool lines)
{
    part.lines = lines;
    part.code = !lines;
    media_show(&part);
}

// What was asked for, once it's there.
static const struct media_view *settled(void)
{
    const struct media_view *v = media_view();
    return v->busy || v->state == MEDIA_WAITING || v->part.code != part.code || v->part.lines != part.lines || v->part.page != part.page ||
        strcmp(v->part.path, part.path) ? NULL : v;
}

// One step further with the next file: a page, or what is on it. True if it's known now.
static bool look(void)
{
    if (unknown < 0) {
        media_show(NULL);
        return false;
    }
    const struct media_file *f = media_file(unknown);
    if (strcmp(part.path, f->path)) want(f->path, 0), fresh = (struct known){0};
    media_show(&part);
    const struct media_view *v = settled();
    if (!v || v->state == MEDIA_UNAVAILABLE) return false;
    bool shown = v->state == MEDIA_SHOWN;
    if (part.lines) {
        static struct ticket t;
        note(part.page, shown && ticket_read(&t, v->text) ? &t : NULL);
    } else if (shown && v->coded) {
        ask(true);
        return false;
    }
    if (shown && part.page + 1 < v->pages && part.page + 1 < PAGES_TRIED) {
        ++part.page;
        ask(false);
        return false;
    }
    if (!shown && !fresh.ways) fresh.ways = FAILED;
    learn(mark(f));
    return true;
}

// "Today", "Tomorrow" or "09 Jan"
static void day_text(char *out, int size, int day, int today)
{
    struct tm date = when_date(day);
    if (day == today || day == today + 1) when_day(out, size, when_moment(day, 720), when_moment(today, 720));
    else when_date_text(out, size, WHEN_SHORT, &date);
}

static void row(int i, struct ui_row *out, void *ctx)
{
    static char day[32], from[80];
    const struct media_file *f = media_file(rows[i].file);
    const struct way *k = rows[i].is;
    int64_t now = *(const int64_t *)ctx;
    const char *start = station_name(k->from), *end = station_name(k->to);
    out->detail = from;
    if (!start || !end) {
        out->text = f->name;
        when_short(from, sizeof from, f->when, now);
        return;
    }
    out->text = end;
    if (k->trip.day) {
        day_text(day, sizeof day, k->trip.day, when_today(now));
        out->tag = day;
        out->dim = k->trip.day < when_today(now);
    }
    if (k->leave >= 0) { // Without the word if that makes room for the station.
        char time[16];
        when_time(time, sizeof time, when_moment(k->trip.day ? k->trip.day : when_today(now), k->leave));
        snprintf(from, sizeof from, T("%s from %s"), time, start);
        if (ui_width(UI_SMALL, from) > UI_W - 2*UI_PAD) snprintf(from, sizeof from, "%s %s", time, start);
    } else snprintf(from, sizeof from, T("From %s"), start);
}

static void list_draw(int64_t now)
{
    int64_t today = wall_clock(now);
    do follow(when_today(today)); while (look());
    if (list.count) ui_list_draw(&list, 2, row, &today);
    else if (media_view()->state == MEDIA_UNAVAILABLE) files_problem(MEDIA_UNAVAILABLE, false);
    else if (!media_listing() && unknown < 0) ui_empty(UI_ICON_TICKET, "No tickets", T("PDF tickets that are saved on the phone appear here."));
    else if (now >= since + FILES_PATIENCE) ui_empty(UI_ICON_TICKET, "Searching", NULL);
    ui_keys("Back", list.count ? "Open" : NULL, list.count ? "Delete" : NULL);
}

// --- one of them ---

static void open_pdf(void)
{
    char what[MEDIA_PATH + 16];
    snprintf(what, sizeof what, "%s\n%d", part.path, good);
    app_show("files", what);
}

static void time_text(char *out, int size, int minute)
{
    *out = 0;
    if (minute >= 0) when_time(out, size, when_moment(ticket.day, minute));
}

// From, to and a train between them, and below that when it leaves, the date and when it arrives, as passes have it on
// other phones. In place of the status bar. Returns the y below.
static int head_draw(int pages, bool names)
{
    char left[16] = "", right[16] = "", middle[48] = "";
    const int bold = ui_height(UI_BOLD), small = ui_height(UI_SMALL), w = UI_W - 2*UI_PAD;
    int y = names ? 6 : (HEAD - bold - small) / 2, high = names ? 2*y + bold + 2*small : HEAD;
    ui_fill(0, 0, UI_W, high, UI_SELECT);
    if (!*ticket.from) {
        ui_text(UI_PAD, y, w, UI_LEFT, UI_BOLD, UI_ON_SELECT, files_name(part.path));
    } else {
        int from = UI_PAD + ui_width(UI_BOLD, ticket.from) + 8, to = UI_W - UI_PAD - ui_width(UI_BOLD, ticket.to) - 8;
        if (names) {
            const char *start = station_name(ticket.from), *end = station_name(ticket.to);
            int second = ui_width(UI_SMALL, end), most = ui_width(UI_SMALL, start) > w/2 - 4 ? w/2 - 4 : w - ui_width(UI_SMALL, start) - 8;
            if (second > most) second = most;
            ui_text(UI_PAD, y, w - second - 8, UI_LEFT, UI_SMALL, UI_ON_SELECT, start);
            ui_text(UI_W - UI_PAD - second - 1, y, second + 1, UI_RIGHT, UI_SMALL, UI_ON_SELECT, end);
            y += small;
        }
        ui_text(UI_PAD, y, UI_W, UI_LEFT, UI_BOLD, UI_ON_SELECT, ticket.from);
        ui_text(to + 8, y, UI_W, UI_LEFT, UI_BOLD, UI_ON_SELECT, ticket.to);
        ui_fill(from, y + bold/2, UI_W/2 - 14 - from, 2, UI_ON_SELECT);
        ui_fill(UI_W/2 + 14, y + bold/2, to - UI_W/2 - 14, 2, UI_ON_SELECT);
        ui_icon(UI_W/2 - 8, y + (bold - 16)/2 + 1, UI_S, UI_ICON_TRAIN, UI_ON_SELECT);
        time_text(left, sizeof left, ticket.leave);
        time_text(right, sizeof right, ticket.trains ? ticket.train[ticket.trains - 1].arrive : -1);
    }
    y += bold;
    struct tm date = when_date(ticket.day);
    if (ticket.day) when_date_text(middle, sizeof middle, WHEN_DAY, &date);
    size_t n = strlen(middle);
    if (pages > 1) snprintf(middle + n, sizeof middle - n, "%s%d/%d", n ? "  " : "", good + 1, pages);
    ui_text(UI_PAD, y, w, UI_LEFT, UI_SMALL, UI_ON_SELECT, left);
    ui_text(UI_PAD, y, w, UI_CENTRE, UI_SMALL, UI_ON_SELECT, middle);
    ui_text(UI_PAD, y, w, UI_RIGHT, UI_SMALL, UI_ON_SELECT, right);
    return high;
}

// Its trains as they run now. Not once the day is over.
static bool live(void)
{
    struct trip trip = trip_of(&ticket);
    int64_t wall = wall_clock(os_now());
    return there && *ticket.from && (trip.legs ? track_end(&trip) + 3*3600000 > wall : ticket.day <= when_today(wall));
}

static enum app_action live_open(void)
{
    struct trip trip = trip_of(&ticket);
    if (!live()) return APP_IGNORED;
    if (trip.legs) track_open(&trip);
    else track_choose(ticket.from, ticket.to);
    return APP_DRAW;
}

static void code_draw(int64_t now)
{
    const struct media_view *v;
    for (;;) {
        bool words = read_page != part.page;
        ask(words);
        v = settled();
        if (!v || v->state != MEDIA_SHOWN) break;
        if (words) {
            ticket_read(&was_read, v->text);
            read_page = part.page;
        } else if (v->coded) {
            good = part.page;
            ticket = was_read;
            there = true;
            break;
        } else if (part.page == good) break;
        // A page without a code, such as the terms, is passed over. Behind the last one it's the last one again.
        else part.page = part.page + way < 0 || part.page + way >= v->pages ? good : part.page + way;
    }
    v = media_view();
    // While the next one comes, the last one stays.
    if (there && v->state == MEDIA_SHOWN && v->pixels && (v->part.code || v->part.lines) && !strcmp(v->part.path, part.path)) {
        head_draw(v->pages, false);
        ui_image(0, HEAD, UI_W, UI_W, v->pixels);
    } else {
        ui_title(files_name(part.path));
        if (v->state > MEDIA_SHOWN) files_problem(v->state, false);
        else if (now >= since + FILES_PATIENCE) ui_empty(UI_ICON_TICKET, "Opening", NULL);
    }
    ui_keys("PDF", there && *ticket.from ? "Details" : NULL, live() ? "Live" : NULL);
}

static enum app_action code_key(enum handset_key k)
{
    const struct media_view *v = settled();
    bool fine = v && v->coded;
    switch (k) {
    case HS_BACK: page = LIST; return APP_DRAW;
    case HS_LEFT_SOFT: open_pdf(); return APP_DRAW;
    case HS_RIGHT_SOFT: return live_open();
    case HS_OK: case HS_DOWN:
        if (!there || !*ticket.from) return APP_IGNORED;
        page = MORE;
        return APP_DRAW;
    case HS_LEFT:
        if (!fine || part.page <= first) return APP_IGNORED;
        part.page += way = -1;
        return APP_DRAW;
    case HS_RIGHT:
        if (!fine || part.page + 1 >= v->pages) return APP_IGNORED;
        part.page += way = 1;
        return APP_DRAW;
    default: return APP_IGNORED;
    }
}

// --- what else it says ---

// Up to three fields side by side, each below its name. Without a name it's a station of the journey, and `more` its train.
enum { ROOM = UI_W - 2*UI_PAD - 4, GAP = 12, WIDE = 48 };
static struct said { struct { const char *label, *text; } field[3]; const char *more; } said[20];
static int says, top, seen;               // Up to `seen`, without it, fit on the screen
static char kept[1600];
static size_t used;

static const char *keep(const char *format, ...)
{
    va_list all;
    char *to = kept + used;
    va_start(all, format);
    int n = vsnprintf(to, sizeof kept - used, format, all);
    va_end(all);
    if (n < 0 || (size_t)n >= sizeof kept - used) return "";
    used += (size_t)n + 1;
    return to;
}

static int field_width(const char *label, const char *text)
{
    int a = label ? ui_width(UI_SMALL, label) : 0, b = ui_width(UI_BOLD, text);
    return (a > b ? a : b) + 1;
}

// Beside the last one if there's room, or in a new row. Nothing if it isn't on the ticket.
static void say(bool beside, const char *label, const char *text)
{
    int i = 0, x = 0;
    if (!*text || says == (int)(sizeof said / sizeof *said)) return;
    if (!says) beside = false;
    for (; beside && i < 3 && said[says - 1].field[i].text; ++i) x += field_width(said[says - 1].field[i].label, said[says - 1].field[i].text) + GAP;
    if (!beside || i == 3 || x + field_width(label, text) > ROOM) memset(&said[says++], 0, sizeof *said), i = 0;
    said[says - 1].field[i].label = label;
    said[says - 1].field[i].text = text;
}

static void gather(void)
{
    char time[16], coach[8], seat[16];
    bool several = ticket.trains > 1;
    memset(said, 0, sizeof said);
    says = 0;
    used = 0;
    if (!several && sscanf(ticket.seat, "Coach %7[^ ,]%*[ ,]Seat%*[s ]%15[^\n]", coach, seat) == 2) {
        say(false, T("Coach"), keep("%s", coach));
        say(true, T("Seat"), keep("%s", seat));
        say(true, T("Passenger"), ticket.who);
    } else {
        if (!several) say(false, T("Seat"), ticket.seat);
        say(false, T("Passenger"), ticket.who);
    }
    say(false, T("Ticket"), ticket.kind);
    say(false, T("Route"), ticket.route);
    if (ticket.trains == 1) say(false, T("Train"), ticket.train[0].name);
    for (int i = 0; i < ticket.trains && several; ++i) {
        const struct ticket_train *t = &ticket.train[i];
        time_text(time, sizeof time, t->leave);
        say(false, NULL, keep("%s  %s", time, t->from));
        said[says - 1].more = keep("%s%s%s", t->name, *t->name && *t->seat ? "\n" : "", t->seat);
        time_text(time, sizeof time, t->arrive);
        say(false, NULL, keep("%s  %s", time, t->to));
    }
    say(false, T("Ticket number"), ticket.number);
}

static int more_draw(int i, int y, bool draw)
{
    const int small = ui_height(UI_SMALL);
    int fields = 0, high = 0, used_up = 0, x = UI_PAD;
    for (; fields < 3 && said[i].field[fields].text; ++fields) used_up += field_width(said[i].field[fields].label, said[i].field[fields].text);
    int gap = fields > 1 ? (ROOM - used_up) / (fields - 1) : 0;
    if (gap > WIDE) gap = WIDE;
    for (int k = 0; k < fields; ++k) {
        const char *label = said[i].field[k].label, *text = said[i].field[k].text;
        int at = y, w = fields == 1 ? ROOM : field_width(label, text);
        if (label) {
            if (draw) ui_text(x, at, w, UI_LEFT, UI_SMALL, UI_MUTED, label);
            at += small;
        }
        if (draw) ui_para(x, at, w, UI_LEFT, UI_BOLD, UI_INK, text);
        at += ui_para_height(w, UI_BOLD, text);
        if (at - y > high) high = at - y;
        x += w + gap;
    }
    y += high;
    if (said[i].more && *said[i].more) {
        if (draw) ui_para(UI_PAD, y, ROOM, UI_LEFT, UI_SMALL, UI_MUTED, said[i].more);
        y += ui_para_height(ROOM, UI_SMALL, said[i].more);
    }
    return y + 6;
}

static void details_draw(void)
{
    gather();
    int start = head_draw(media_view()->pages, true), y = start + 10;
    ui_notches(start);
    for (seen = top; seen < says && more_draw(seen, y, false) <= UI_BOTTOM + 4; ++seen) y = more_draw(seen, y, true);
    if (top || seen < says) ui_scroll(start + 8, UI_BOTTOM, top, seen - top, says);
    ui_keys("PDF", "Code", live() ? "Live" : NULL);
}

static enum app_action details_key(enum handset_key k)
{
    switch (k) {
    case HS_LEFT_SOFT: open_pdf(); return APP_DRAW;
    case HS_RIGHT_SOFT: return live_open();
    case HS_DOWN:
        if (seen >= says) return APP_IGNORED;
        ++top;
        return APP_DRAW;
    case HS_UP: if (top) { --top; return APP_DRAW; } // fall through
    case HS_BACK: case HS_OK:
        page = CODE;
        top = 0;
        return APP_DRAW;
    default: return APP_IGNORED;
    }
}

// --- the app ---

static void open(int64_t now)
{
    load();
    for (int i = 0; i < FILES; ++i) if (known.file[i].ways == FAILED) known.file[i].file = 0;
    list = (struct ui_list){0};
    *chosen = *part.path = 0;
    top = 0;
    page = LIST;
    since = now;
    media_list(MEDIA_DOCUMENT);
}

static void close(void)
{
    page = LIST;
    media_close();
}

static enum app_action key(enum handset_key k, int64_t now)
{
    lit_until = now + LIT_MS;
    if (page == CODE) return code_key(k);
    if (page == MORE) return details_key(k);
    follow(when_today(wall_clock(now)));
    if (page == REMOVE) {
        if (k == HS_OK) {
            if (list.count) for (int i = 0; i < FILES; ++i) if (known.file[i].file == mark(media_file(rows[list.selected].file))) known.file[i] = (struct known){0};
            media_delete(chosen);
            store_save("tickets", &known, sizeof known);
            track_learnt();
        } else if (k != HS_BACK && k != HS_LEFT_SOFT) return APP_IGNORED;
        page = LIST;
        return APP_DRAW;
    }
    if (k == HS_BACK || k == HS_LEFT_SOFT || k == HS_LEFT) return APP_BACK;
    if (ui_list_key(&list, k)) {
        choose();
        return APP_DRAW;
    }
    if (!list.count) return APP_IGNORED;
    if (k == HS_OK || k == HS_RIGHT) {
        want(chosen, rows[list.selected].is->page);
        first = good = part.page;
        for (int i = 0; i < list.count; ++i)
            if (rows[i].file == rows[list.selected].file && rows[i].is->page < first) first = rows[i].is->page;
        read_page = -1;
        there = false;
        since = now;
        page = CODE;
    } else if (k == HS_RIGHT_SOFT) page = REMOVE;
    else return APP_IGNORED;
    return APP_DRAW;
}

static void draw(int64_t now)
{
    if (page == CODE) code_draw(now);
    else if (page == MORE) details_draw();
    else if (page == REMOVE) {
        ui_confirm(UI_ICON_DELETE, "Delete this file?", files_name(chosen));
        ui_keys("Back", "Delete", NULL);
    } else list_draw(now);
}

static int64_t next(int64_t now)
{
    return media_view()->state != MEDIA_SHOWN && now < since + FILES_PATIENCE ? since + FILES_PATIENCE : APP_IDLE;
}

// A gate reads it best at full light, and the owner may stand in a queue.
static bool bright(int64_t now) { return page == CODE && there && !media_view()->busy && now < lit_until; }

const struct app tickets_app = { .name = N_("Tickets"), .open = open, .close = close, .key = key, .draw = draw, .next = next, .bright = bright };
