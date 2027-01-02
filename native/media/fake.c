// Pictures and documents for the PC build, the tests and the simulator. They are
// worked out as they are drawn, so that there are no files to carry along.
#include "fake.h"
#include "media.h"
#include "platform.h"
#include "text.h"
#include <lvgl.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define DAY 86400000LL
LV_FONT_DECLARE(ui_sans_14)
LV_FONT_DECLARE(ui_sans_21)

int fake_media_delay = 40;                // ms until an answer
enum media_state fake_media_state = MEDIA_SHOWN;
enum media_kept fake_media_keeps = MEDIA_KEPT;
const char *fake_media_password;
int fake_media_letters;
bool fake_media_return;

static const char pictures_at[] = "/phone/Pictures/", documents_at[] = "/phone/Documents/", card_at[] = "/media/card/DCIM/",
    music_at[] = "/media/card/Music/", recordings_at[] = "/phone/Music/";
static const struct { const char *folder, *name; int hours, kilobytes; } made[] = {
    { pictures_at, "Harbour.jpg", 3, 2400 }, { pictures_at, "Hills.jpg", 4, 3100 }, { card_at, "IMG_0231.jpg", 5, 2900 },
    { documents_at, "Train ticket.pdf", 20, 84 }, { card_at, "IMG_0230.jpg", 30, 2800 }, { pictures_at, "Map.png", 31, 480 },
    { card_at, "VID_0042.mp4", 32, 18400 },
    { documents_at, "Household budget.xlsx", 50, 31 }, { documents_at, "Packing list.txt", 75, 1 },
    { documents_at, "Rental agreement.docx", 90, 1260 }, { documents_at, "Walking club.zip", 120, 5230 },
    { card_at, "IMG_0214.jpg", 170, 3300 }, { card_at, "IMG_0213.jpg", 171, 3000 }, { card_at, "IMG_0209.jpg", 172, 2600 },
    { card_at, "IMG_0198.jpg", 173, 2700 }, { card_at, "The lighthouse keeper.epub", 300, 720 }, { card_at, "IMG_0197.jpg", 900, 2750 },
    { card_at, "Guitar lesson 4.pdf", 950, 410 }, { recordings_at, "Recording 12.m4a", 960, 5900 },
    { music_at, "01 First light.mp3", 1100, 4900 }, { music_at, "02 Salt and rope.mp3", 1101, 4500 },
    { music_at, "03 Home before the rain.mp3", 1102, 6000 }, { card_at, "IMG_0151.jpg", 2000, 3200 }, { card_at, "IMG_0150.jpg", 2001, 3150 },
    { card_at, "IMG_0149.jpg", 2002, 3050 }
};
enum { LETTERS = 90 };
static struct { char path[80]; int64_t when, size; } files[COUNT(made) + LETTERS];
static int count, letters;
static enum media_kind listed;
static bool listing, filled;

static void fill_list(void)
{
    for (; letters; --letters) --count;                  // They are last.
    for (count = filled ? count : 0; !filled && count < COUNT(made); ++count) {
        snprintf(files[count].path, sizeof files[count].path, "%s%s", made[count].folder, made[count].name);
        files[count].when = -made[count].hours * 3600000LL;
        files[count].size = made[count].kilobytes * 1000LL;
    }
    filled = true;
    for (; letters < fake_media_letters && letters < LETTERS; ++letters, ++count) {
        if (!letters && fake_media_return) snprintf(files[count].path, sizeof files[count].path, "%sReturn ticket.pdf", documents_at);
        else snprintf(files[count].path, sizeof files[count].path, "%sLetter %d.pdf", documents_at, letters + 1);
        files[count].when = -(3000 + letters) * 3600000LL;
        files[count].size = 90000 + letters;
    }
}

static bool in_list(int i) { return listed == MEDIA_ALL || media_kind(files[i].path, NULL) == listed; }

static int64_t clock_now;
void media_list(enum media_kind kind) { fill_list(); listed = kind; listing = kind != MEDIA_NONE; }
enum media_kind media_listed(void) { return listed; }
bool media_listing(void) { return listing; }
int media_count(void)
{
    int n = 0;
    for (int i = 0; i < count && !listing && listed != MEDIA_NONE; ++i) n += in_list(i);
    return n;
}
const struct media_file *media_file(int i)
{
    static struct media_file out;
    int at = 0;
    if (i < 0 || i >= media_count()) return NULL;
    while (!in_list(at) || i--) ++at;
    int64_t wall = wall_clock(clock_now);
    wall -= wall % 3600000;                                 // A file's time stays as it is while the clock goes on.
    out = (struct media_file){ .path = files[at].path, .name = strrchr(files[at].path, '/') + 1, .kind = media_kind(files[at].path, NULL),
                               .when = wall ? wall + files[at].when : 0, .size = files[at].size };
    return &out;
}

void media_delete(const char *path)
{
    for (int i = 0; i < count; ++i) {
        if (strcmp(files[i].path, path)) continue;
        letters -= i >= count - letters;
        memmove(&files[i], &files[i + 1], sizeof files[i] * (size_t)(--count - i));
        return;
    }
}

static enum media_kept kept;
bool media_keep(const char *path) { (void)path; kept = MEDIA_KEEPING; return true; }
enum media_kept media_kept(void) { return kept; }
bool media_ours(const char *path) { return !strncmp(path, "/phone/", 7) || !strncmp(path, "/media/card/", 12); }

// --- pictures ---

static uint16_t mix(const uint8_t a[3], const uint8_t b[3], float t)
{
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    int r = (int)(a[0] + (b[0] - a[0]) * t), g = (int)(a[1] + (b[1] - a[1]) * t), bl = (int)(a[2] + (b[2] - a[2]) * t);
    return (uint16_t)(r >> 3 << 11 | g >> 2 << 5 | bl >> 3);
}

// A sky with a sun or a moon over some rows of hills, or over the sea.
static uint16_t scene(int n, float u, float v, float shape)
{
    static const uint8_t skies[][2][3] = {
        { {38, 84, 160}, {246, 186, 120} }, { {92, 156, 222}, {222, 238, 250} }, { {16, 20, 48}, {70, 60, 110} },
        { {250, 128, 92}, {255, 222, 150} }, { {120, 146, 170}, {214, 220, 222} }, { {40, 110, 130}, {190, 226, 206} }
    };
    static const uint8_t grounds[][2][3] = {
        { {70, 110, 90}, {20, 42, 40} }, { {110, 168, 72}, {34, 78, 36} }, { {44, 46, 86}, {8, 10, 26} },
        { {150, 70, 82}, {50, 20, 46} }, { {140, 128, 96}, {66, 56, 44} }, { {60, 140, 130}, {12, 56, 70} }
    };
    int p = n % COUNT(skies);
    float sun = (float)(n * 37 % 60 + 20) / 100, high = (float)(n * 23 % 25 + 15) / 100, horizon = 0.5f + (float)(n * 13 % 15) / 100;
    float dx = u - sun, dy = v - high, far = dx * dx * shape * shape + dy * dy;
    bool sea = n % 3 == 0;
    static const uint8_t light[3] = { 255, 246, 214 };
    for (int i = 3; i-- && !sea;) {
        float ridge = horizon + 0.13f * (float)i + 0.05f * sinf(u * (float)(5 + i * 3) + (float)(n * 2 + i)) +
                      0.02f * sinf(u * 17 + (float)(n + i * 5));
        if (v > ridge) return mix(grounds[p][0], grounds[p][1], (float)i * 0.32f + (v - ridge) * 1.2f);
    }
    if (sea && v > horizon) {
        float deep = (v - horizon) / (1 - horizon), wave = sinf(v * v * 190 + 3 * sinf(u * 9 + v * 30));
        if (fabsf(dx) < 0.03f + deep * 0.12f && wave > 0.1f) return mix(grounds[p][0], light, 0.8f - deep * 0.3f);
        return mix(skies[p][1], grounds[p][1], 0.35f + deep * 0.6f + wave * 0.05f);
    }
    if (far < 0.004f) return mix(light, light, 0);
    uint16_t sky = mix(skies[p][0], skies[p][1], v / horizon);
    return far < 0.03f ? mix(skies[p][1], light, 1 - far / 0.03f) | (sky & 0x0841) : sky;
}

void fake_media_scene(int n, float aside, int turn, uint16_t *out, int w, int h)
{
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float u = ((float)x + 0.5f) / (float)w, v = ((float)y + 0.5f) / (float)h, swap = u;
            if (turn & 1) u = turn & 2 ? 1 - v : v, v = turn & 2 ? swap : 1 - swap;
            else if (turn & 2) u = 1 - u, v = 1 - v;
            out[y * w + x] = scene(n, u + aside, v, turn & 1 ? (float)h / (float)w : (float)w / (float)h);
        }
}

static int number_of(const char *path)
{
    int n = 0;
    for (int i = 0; i < COUNT(made); ++i) {
        if (!strcmp(strrchr(path, '/') + 1, made[i].name)) return n;
        n += media_kind(made[i].name, NULL) == MEDIA_PICTURE;
    }
    n = 0;
    for (; *path; ++path) n = (n * 31 + *path) & 0xFFFF;
    return n;
}

// Every third one was taken with the phone upright.
static void shape(int n, int *w, int *h) { *w = n % 3 == 1 ? 2448 : 3264; *h = n % 3 == 1 ? 3264 : 2448; }
static bool is_cover(const char *path) { return !strncmp(path, "/spotify/", 9); } // Those are square.

// --- documents ---

struct line { short y; bool large; const char *text; };
static const struct line ticket[] = {
    { 16, true, "Train ticket" }, { 52, false, "Manchester Piccadilly to York" }, { 72, false, "Saturday 9 January 2027" },
    { 106, false, "Departs   10:15   Platform 14" }, { 126, false, "Arrives   11:37" }, { 160, false, "Coach C, seat 42, by the window" },
    { 180, false, "1 adult, advance single" }, { 200, false, "Price: 18.40" }, { 236, false, "Show this page to the guard." },
    { 256, false, "Please be on the platform two" }, { 276, false, "minutes before departure." }
}, agreement[] = {
    { 16, true, "Rental agreement" }, { 52, false, "This agreement is made between" }, { 72, false, "the landlord and the tenant for" },
    { 92, false, "the flat at 12 Example Street." }, { 126, false, "1. The rent is due on the first" }, { 146, false, "day of each month." },
    { 180, false, "2. The tenant keeps the flat in" }, { 200, false, "good order and reports any" }, { 220, false, "damage within three days." },
    { 254, false, "3. Either side may end this" }, { 274, false, "agreement with two months'" }, { 294, false, "notice in writing." }
}, lesson[] = {
    { 16, true, "Lesson 4" }, { 52, false, "Warm up with the scale of G for" }, { 72, false, "five minutes, slowly." },
    { 106, false, "Then change from G to C and" }, { 126, false, "back, four beats for each." }, { 160, false, "Play along with the recording" },
    { 180, false, "once you can do it without" }, { 200, false, "looking at your hand." }
};
// The same as a railway's own page has it, by place. See media_part.lines.
static const char ticket_lines[] =
    "392\t560\t28\tR5CD99BBXRW\n80\t640\t30\t09 Jan 2027\n560\t640\t30\tMAN - YRK\n80\t720\t34\tManchester Piccadilly\n560\t720\t34\tYork\n"
    "80\t860\t22\tTICKET TYPE\n80\t890\t30\tAdvance Single\n560\t860\t22\tROUTE\n560\t890\t30\tBooked trains only\n80\t960\t30\tADULT\n"
    "80\t1100\t30\tItinerary - Mandatory Reservations\n120\t1150\t30\tManchester Piccadilly\n120\t1190\t30\t10:15\n"
    "120\t1230\t30\tTrain to Newcastle\n120\t1270\t30\tTransPennine Express\n560\t1270\t30\tCoach C Seat 42\n120\t1310\t30\t11:37\n120\t1350\t30\tYork";
static const char *const return_lines[] = {
    "560\t100\t30\tYRK - LDS\n80\t100\t30\t12 Jan 2027\n80\t300\t30\tItinerary\n80\t340\t30\tYork\n80\t380\t30\t09:08\n80\t420\t30\tTrain to Leeds\n"
    "80\t460\t30\t09:40\n80\t500\t30\tLeeds", "80\t100\t30\tConditions of travel",
    "560\t100\t30\tLDS - YRK\n80\t100\t30\t13 Jan 2027\n80\t300\t30\tItinerary\n80\t340\t30\tLeeds\n80\t380\t30\t23:45\n80\t420\t30\tTrain to York\n"
    "80\t460\t30\t00:14\n80\t500\t30\tYork"
};
static const struct document { const char *name; enum media_form form; const struct line *lines; int count, pages; const char *text; } documents[] = {
    { "Train ticket.pdf", MEDIA_AS_PAGES, ticket, COUNT(ticket), 1, NULL },
    { "Return ticket.pdf", MEDIA_AS_PAGES, ticket, COUNT(ticket), 3, NULL },
    { "Rental agreement.docx", MEDIA_AS_PAGES, agreement, COUNT(agreement), 12, NULL },
    { "Guitar lesson 4.pdf", MEDIA_AS_PAGES, lesson, COUNT(lesson), 3, NULL },
    { "The lighthouse keeper.epub", MEDIA_AS_BOOK, NULL, 0, 6,
      "The boat came on Tuesdays, when the weather let it. Anna heard the engine long before she saw it, and put the kettle on.\n\n"
      "There was always a bag of letters, a sack of potatoes and something that nobody had asked for. This time it was a goat." },
    { "Packing list.txt", MEDIA_AS_TEXT, NULL, 0, 1,
      "Packing list\n\nTent and pegs\nSleeping bags (2)\nStove, and gas for three days\nWaterproof jackets\nFirst aid kit\n"
      "Torch\nMap and compass\nTin opener!\n\nAsk Sam to water the plants." },
    { "Walking club.zip", MEDIA_AS_LIST, NULL, 0, 1,
      "0\tPacking list.txt\n1\tRoute/Train ticket.pdf\n2\tPhotos/Top of the hill.jpg\n3\tPhotos/Lunch.jpg\n4\tTrack.gpx\n" },
    { "Household budget.xlsx", MEDIA_AS_TABLE, NULL, 0, 2,
      "Item\tJanuary\tFebruary\tMarch\nRent\t850.00\t850.00\t850.00\nFood\t312.40\t287.15\t330.90\nPower\t94.20\t101.75\t88.10\n"
      "Water\t31.00\t31.00\t31.00\nBus and train\t76.50\t64.00\t82.30\nPhone\t12.00\t12.00\t12.00\nClothes\t45.99\t\t120.00\n"
      "Presents\t\t25.00\t18.50\nGarden\t8.75\t\t61.20\nTotal\t1430.84\t1370.90\t1594.00\n" }
};
enum { PAGE_H = 340, FIRST_COLUMN = 104, COLUMN = 76, ROW = 20 };

static const struct document *document_of(const char *path)
{
    const char *name = strrchr(path, '/') + 1, *ending = strrchr(name, '.');
    for (int i = 0; i < COUNT(documents); ++i) if (!strcmp(name, documents[i].name)) return &documents[i];
    for (int i = 0; i < COUNT(documents) && ending; ++i) if (!strcmp(ending, strrchr(documents[i].name, '.'))) return &documents[i];
    return NULL;
}

static uint16_t screens[2][240 * 320];
static int front;

static void put(lv_layer_t *layer, const char *text, size_t n, bool large, int x, int y, int w, bool right)
{
    char part[400];
    lv_draw_label_dsc_t label;
    lv_draw_label_dsc_init(&label);
    text_copy(part, n + 1 < sizeof part ? n + 1 : sizeof part, text);
    label.font = large ? &ui_sans_21 : &ui_sans_14;
    label.color = lv_color_hex(0x202020);
    label.text = part;
    label.text_local = true;
    label.align = right ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT;
    lv_area_t area = { x, y, x + w - 1, y + 400 };
    lv_draw_label(layer, &label, &area);
}

// The letters come in two sizes. Closer than that they are only made larger.
static void draw_document(const struct document *d, struct media_part *at, uint16_t *out)
{
    static uint8_t drawn[240 * 320 * 2] __attribute__((aligned(64)));
    int zoom = at->zoom > 1 ? 2 : 1, bigger = d->form == MEDIA_AS_BOOK ? 1 : at->zoom / zoom, left = -at->x / bigger, top = -at->y / bigger;
    lv_obj_t *canvas = lv_canvas_create(NULL);
    lv_layer_t layer;
    lv_canvas_set_buffer(canvas, drawn, at->w, at->h, LV_COLOR_FORMAT_RGB565);
    lv_canvas_fill_bg(canvas, lv_color_white(), LV_OPA_COVER);
    lv_canvas_init_layer(canvas, &layer);
    char number[16];
    snprintf(number, sizeof number, "%d", at->page + 1);
    if (d->form == MEDIA_AS_BOOK) put(&layer, d->text, strlen(d->text), zoom > 1, 12, 8, 216, false);
    else if (d->form == MEDIA_AS_TABLE) {
        int y = top, x = left, column = 0;
        for (const char *s = d->text; *s;) {
            size_t n = strcspn(s, "\t\n");
            int w = (column ? COLUMN : FIRST_COLUMN) * zoom;
            put(&layer, s, n, zoom > 1, x + 4, y + 2, w - 8, column > 0);
            x += w;
            ++column;
            if (s[n] == '\n') y += ROW * zoom, x = left, column = 0;
            s += n + 1;
        }
    } else {
        for (int i = 0; i < d->count; ++i)
            put(&layer, d->lines[i].text, strlen(d->lines[i].text), zoom > 1 || d->lines[i].large, 12 * zoom + left, d->lines[i].y * zoom + top, 600, false);
        put(&layer, number, strlen(number), zoom > 1, 116 * zoom + left, (PAGE_H - 24) * zoom + top, 60, false);
    }
    lv_canvas_finish_layer(canvas, &layer);
    const uint16_t *from = (const uint16_t *)(const void *)drawn;
    for (int y = 0; y < at->h; ++y)
        for (int x = 0; x < at->w; ++x) out[y * at->w + x] = from[y / bigger * at->w + x / bigger];
    lv_obj_delete(canvas);
}

// Looks like the code of a ticket, with the rings in its middle. It says nothing.
static void draw_code(const struct media_part *at, uint16_t *out)
{
    enum { SIDE = 57, EACH = 4 };
    int left = (at->w - SIDE * EACH) / 2, top = (at->h - SIDE * EACH) / 2;
    for (int y = 0; y < at->h; ++y)
        for (int x = 0; x < at->w; ++x) {
            int u = (x - left + EACH) / EACH - 1, v = (y - top + EACH) / EACH - 1;
            bool inside = u >= 0 && v >= 0 && u < SIDE && v < SIDE;
            int a = abs(u - SIDE / 2), b = abs(v - SIDE / 2), ring = a > b ? a : b;
            unsigned mixed = ((unsigned)(v * SIDE + u + at->page * 7919) * 2654435761u) >> 13;
            out[y * at->w + x] = inside && (ring < 7 ? ring % 2 == 0 : (mixed ^ mixed >> 7) & 1) ? 0 : 0xFFFF;
        }
}

// --- what was asked for ---

static struct media_part want;
static struct media_view view;
static bool wanted;
static int64_t due;
static char words[1200];

static int clamp(int v, int low, int high) { return v > high ? high : v < low ? low : v; }

static void look(void)
{
    enum media_state state = fake_media_state;
    bool picture = media_kind(want.path, NULL) == MEDIA_PICTURE;
    const struct document *d = picture ? NULL : document_of(want.path);
    if (!picture && fake_media_password && strcmp(want.password, fake_media_password)) state = MEDIA_PASSWORD_NEEDED;
    if (!picture && !d && state == MEDIA_SHOWN) state = MEDIA_UNKNOWN;
    bool larger = d && d->form == MEDIA_AS_BOOK && view.state == MEDIA_SHOWN && !strcmp(view.part.path, want.path) && view.part.zoom != want.zoom;
    int last = view.part.zoom;
    view = (struct media_view){ .state = state, .part = want, .asked = want.page, .title = "" };
    if (state != MEDIA_SHOWN) return;
    view.form = d ? d->form : MEDIA_AS_PICTURE;
    view.pages = d ? d->pages : 1;
    if (view.form == MEDIA_AS_TABLE) view.title = want.page ? "Last year" : "This year";
    if (view.form == MEDIA_AS_BOOK) {
        view.pages *= want.zoom;
        if (larger) view.part.page = want.page * want.zoom / last;
    }
    view.part.page = clamp(view.part.page, 0, view.pages - 1);
    if (d && d->text && view.form >= MEDIA_AS_TEXT) {
        view.text = d->text;
        return;
    }
    if (want.words && view.form == MEDIA_AS_PAGES) {
        *words = 0;
        for (int i = 0; i < d->count; ++i) {
            bool new = i && d->lines[i].y - d->lines[i - 1].y > 24;
            size_t n = strlen(words);
            snprintf(words + n, sizeof words - n, "%s%s", new ? "\n\n" : i ? " " : "", d->lines[i].text);
        }
        view.text = words;
        return;
    }
    if (want.lines) {
        view.text = d == &documents[0] ? ticket_lines : d == &documents[1] ? return_lines[view.part.page] : "";
        view.pixels = screens[front];
        return;
    }
    if (want.code) {
        view.coded = d == &documents[0] || (d == &documents[1] && view.part.page != 1);
        if (!view.coded) return;
        front = !front;
        draw_code(&want, screens[front]);
        view.width = want.w;
        view.height = want.h;
        view.pixels = screens[front];
        return;
    }
    int n = number_of(want.path), w = 240, h = PAGE_H;
    bool turned = want.turn & 1;
    if (view.form == MEDIA_AS_BOOK) h = want.h;
    if (view.form == MEDIA_AS_TABLE) {
        w = FIRST_COLUMN + 3 * COLUMN;
        h = 0;
        for (const char *s = d->text; *s; ++s) h += *s == '\n' ? ROW : 0;
    }
    if (!d) {
        shape(n, &w, &h);
        if (is_cover(want.path)) w = h;
        if (turned) { int swap = w; w = h; h = swap; }
        float fit = (float)want.w / (float)w;
        if ((float)want.h / (float)h < fit) fit = (float)want.h / (float)h;
        w = (int)((float)w * fit + 0.5f);
        h = (int)((float)h * fit + 0.5f);
    }
    bool grows = view.form != MEDIA_AS_BOOK;
    view.width = grows ? w * want.zoom : w;
    view.height = grows ? h * want.zoom : h;
    view.closer = want.zoom < (!d ? 8 : view.form == MEDIA_AS_PAGES ? 4 : 2);
    struct media_part *at = &view.part;
    if (at->w > view.width) at->w = view.width;
    if (at->h > view.height) at->h = view.height;
    at->x = clamp(at->x, 0, view.width - at->w);
    at->y = clamp(at->y, 0, view.height - at->h);
    front = !front;
    uint16_t *out = screens[front];
    view.pixels = out;
    if (d) {
        draw_document(d, at, out);
        return;
    }
    for (int y = 0; y < at->h; ++y)
        for (int x = 0; x < at->w; ++x) {
            float u = (float)(at->x + x) / (float)view.width, v = (float)(at->y + y) / (float)view.height;
            float a = u, b = v;
            if ((want.turn & 3) == 1) a = v, b = 1 - u;
            if ((want.turn & 3) == 2) a = 1 - u, b = 1 - v;
            if ((want.turn & 3) == 3) a = 1 - v, b = u;
            out[y * at->w + x] = scene(n, a, b, turned ? (float)h / (float)w : (float)w / (float)h);
        }
}

void media_show(const struct media_part *part)
{
    if (!part) {
        wanted = false;
        view = (struct media_view){0};
        return;
    }
    if (wanted && !memcmp(part, &want, sizeof want)) return;
    if (view.state > MEDIA_SHOWN && strcmp(part->path, want.path)) view.state = MEDIA_WAITING;
    want = *part;
    wanted = view.busy = true;
    due = clock_now + fake_media_delay;
}

const struct media_view *media_view(void)
{
    if (!view.title) view.title = "";
    return &view;
}

static char taken[MEDIA_PATH];
static int64_t out_at;
void media_take(int number, const char *name)
{
    snprintf(taken, sizeof taken, "/opened/%d/%s", number, name);
    out_at = clock_now + fake_media_delay;
}
void media_untake(void) { *taken = 0; }
void media_adopt(int file, const char *name) { (void)file; media_take(0, name); }
enum media_state media_adopted(const char **path) { return media_taken(path); }
enum media_state media_taken(const char **path)
{
    *path = taken;
    return out_at ? MEDIA_WAITING : fake_media_state;
}

const uint16_t *media_thumb(const char *path, bool *bad)
{
    static struct { char path[80]; uint16_t pixels[MEDIA_THUMB * MEDIA_THUMB]; } *small;
    static int next;
    *bad = fake_media_state > MEDIA_SHOWN;
    if (*bad || (!small && !(small = calloc(16, sizeof *small)))) return NULL;
    for (int i = 0; i < 16; ++i) if (!strcmp(small[i].path, path)) return small[i].pixels;
    COPY(small[next].path, path);
    int n = number_of(path), w, h;
    shape(n, &w, &h);
    float across = w > h ? (float)h / (float)w : 1, down = h > w ? (float)w / (float)h : 1;
    for (int i = 0; i < MEDIA_THUMB * MEDIA_THUMB; ++i) {
        float u = (float)(i % MEDIA_THUMB) / MEDIA_THUMB - 0.5f, v = (float)(i / MEDIA_THUMB) / MEDIA_THUMB - 0.5f;
        small[next].pixels[i] = scene(n, 0.5f + u * across, 0.5f + v * down, (float)w / (float)h);
    }
    const uint16_t *pixels = small[next].pixels;
    next = (next + 1) % 16;
    return pixels;
}

void media_close(void)
{
    media_show(NULL);
    memset(&want, 0, sizeof want);
}

bool media_update(int64_t now, bool dark)
{
    static int64_t keeps;
    bool changed = listing;
    clock_now = now;
    listing = false;
    if (kept == MEDIA_KEEPING && !keeps) keeps = now + 600;
    if (keeps && now >= keeps) {
        keeps = 0;
        kept = fake_media_keeps;
        changed = true;
    }
    if (out_at && now >= out_at) {
        out_at = 0;
        changed = true;
    }
    if (!dark && wanted && view.busy && now >= due) {
        look();
        changed = true;
    }
    return changed;
}

int media_wait(struct pollfd *peers, int timeout, int64_t now)
{
    for (int i = 0; i < MEDIA_PEERS; ++i) peers[i] = (struct pollfd){ .fd = -1 };
    int wait = listing ? 0 : kept == MEDIA_KEEPING || out_at ? 20 : wanted && view.busy ? due > now ? (int)(due - now) : 0 : -1;
    return wait < 0 || (timeout >= 0 && timeout < wait) ? timeout : wait;
}
