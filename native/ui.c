// The drawing kit in ui.h. LVGL lays out and blends, this file decides how
// each theme looks. A frame is built from scratch: screens are small, redraws
// are rare and a screen never has to undo what the last one left behind.
#include "ui.h"
#include <lvgl.h>
#include <stdio.h>
#include <string.h>
#include "mark.h"

LV_FONT_DECLARE(vt323_18)
LV_FONT_DECLARE(ui_ink_16)
LV_FONT_DECLARE(ui_ink_16b)
LV_FONT_DECLARE(ui_ink_20)
LV_FONT_DECLARE(ui_ink_20b)
LV_FONT_DECLARE(ui_ink_24b)
LV_FONT_DECLARE(ui_ink_64)
LV_FONT_DECLARE(ui_sans_14)
LV_FONT_DECLARE(ui_sans_17)
LV_FONT_DECLARE(ui_sans_17b)
LV_FONT_DECLARE(ui_sans_21)
LV_FONT_DECLARE(ui_sans_21b)
LV_FONT_DECLARE(ui_sans_68)
LV_FONT_DECLARE(ui_pixel_12)
LV_FONT_DECLARE(ui_pixel_24)
LV_FONT_DECLARE(ui_pixel_36)
LV_FONT_DECLARE(ui_line_16)
LV_FONT_DECLARE(ui_line_24)
LV_FONT_DECLARE(ui_line_36)

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

struct theme {
    const char *name;
    uint32_t tones[UI_TONES];
    const lv_font_t *fonts[2][UI_FONTS], *icons[3];
    int radius;
    bool caps, rules, pill;
};
// Ink, accent, muted, alert, line, field, background, selection, on selection.
static const struct theme themes[UI_THEMES] = {
    [UI_MATRIX] = { "Matrix",
        {0xbcffba, 0x31ff48, 0x66cf6d, 0xff3a32, 0x14581c, 0x06220a, 0x000000, 0x31ff48, 0x000000},
        {{&ui_ink_16, &ui_ink_20, &ui_ink_20b, &ui_ink_64}, {&ui_ink_20, &ui_ink_24b, &ui_ink_24b, &ui_ink_64}},
        {&ui_pixel_12, &ui_pixel_24, &ui_pixel_36}, 0, true, true, false },
    // Two colours only. Muted and accent text differ by weight and place.
    [UI_ONE_BIT] = { "One Bit",
        {0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0xefece2, 0xefece2, 0x000000, 0xefece2},
        {{&ui_ink_16, &ui_ink_20, &ui_ink_20b, &ui_ink_64}, {&ui_ink_20, &ui_ink_24b, &ui_ink_24b, &ui_ink_64}},
        {&ui_pixel_12, &ui_pixel_24, &ui_pixel_36}, 0, false, true, false },
    [UI_MINIMAL] = { "Minimal",
        {0xf4f4f4, 0xffffff, 0x9a9a9a, 0xff8a7a, 0x2c2c2c, 0x202020, 0x101010, 0x2e2e2e, 0xffffff},
        {{&ui_sans_14, &ui_sans_17, &ui_sans_17b, &ui_sans_68}, {&ui_sans_17, &ui_sans_21, &ui_sans_21b, &ui_sans_68}},
        {&ui_line_16, &ui_line_24, &ui_line_36}, 9, false, false, true },
};
static const struct theme *look = &themes[0];
static bool large, on_cover;
static lv_obj_t *title_label;
static lv_display_t *display;
static uint16_t pixels[UI_H * UI_W] __attribute__((aligned(8)));
struct ui_status ui_status = { .battery = -1, .signal = -1, .wifi = -1 };

static void flush(lv_display_t *d, const lv_area_t *area, uint8_t *data)
{
    (void)area;
    (void)data;
    lv_display_flush_ready(d);
}

void ui_init(void)
{
    if (display) return;
    lv_init();
    display = lv_display_create(UI_W, UI_H);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(display, flush);
    lv_display_set_buffers(display, pixels, NULL, sizeof pixels, LV_DISPLAY_RENDER_MODE_FULL);
}

void ui_theme(enum ui_theme_id theme, bool large_text)
{
    look = &themes[theme < UI_THEMES ? theme : 0];
    large = large_text;
}

const char *ui_theme_name(int theme) { return themes[theme].name; }
uint32_t ui_colour(enum ui_tone tone) { return look->tones[tone]; }
uint16_t *ui_frame(void) { return pixels; }
static const lv_font_t *font_of(enum ui_font font) { return look->fonts[large][font]; }
int ui_height(enum ui_font font) { return font_of(font)->line_height; }

static lv_obj_t *label(int x, int y, int w, int h, enum ui_align align, const lv_font_t *font, uint32_t colour,
                       const char *text, lv_label_long_mode_t mode)
{
    static const lv_text_align_t aligns[] = { LV_TEXT_ALIGN_LEFT, LV_TEXT_ALIGN_CENTER, LV_TEXT_ALIGN_RIGHT };
    lv_obj_t *obj = lv_label_create(lv_screen_active());
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_align(obj, aligns[align], 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(colour), 0);
    lv_label_set_long_mode(obj, mode);
    lv_label_set_text(obj, text);
    return obj;
}

int ui_width(enum ui_font font, const char *text)
{
    lv_point_t size;
    lv_text_get_size(&size, text, font_of(font), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

int ui_text(int x, int y, int w, enum ui_align align, enum ui_font font, enum ui_tone tone, const char *text)
{
    int h = ui_height(font);
    if (text && *text && w > 0) label(x, y, w, h, align, font_of(font), look->tones[tone], text, LV_LABEL_LONG_MODE_DOTS);
    return y + h;
}

int ui_para_height(int w, enum ui_font font, const char *text)
{
    lv_point_t size;
    lv_text_get_size(&size, text, font_of(font), 0, 2, w, LV_TEXT_FLAG_NONE);
    return size.y;
}

int ui_para(int x, int y, int w, enum ui_align align, enum ui_font font, enum ui_tone tone, const char *text)
{
    if (!text || !*text) return y;
    int h = ui_para_height(w, font, text), bottom = on_cover ? UI_COVER_H : UI_BOTTOM;
    int step = ui_height(font) + 2, room = (bottom - y + 2) / step * step - 2;
    if (room < ui_height(font)) return y + h;
    lv_obj_t *obj = label(x, y, w, h < room ? h : room, align, font_of(font), look->tones[tone], text,
                          h <= room ? LV_LABEL_LONG_MODE_WRAP : LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_line_space(obj, 2, 0);
    return y + h;
}

static lv_obj_t *box(int x, int y, int w, int h)
{
    lv_obj_t *obj = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    return obj;
}

static lv_obj_t *fill(int x, int y, int w, int h, uint32_t colour)
{
    lv_obj_t *obj = box(x, y, w, h);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(colour), 0);
    return obj;
}

void ui_fill(int x, int y, int w, int h, enum ui_tone tone) { fill(x, y, w, h, look->tones[tone]); }

void ui_select(int x, int y, int w, int h)
{
    lv_obj_set_style_radius(fill(x, y, w, h, look->tones[UI_SELECT]), look->radius, 0);
}

static lv_obj_t *outline(int x, int y, int w, int h, enum ui_tone tone)
{
    lv_obj_t *obj = box(x, y, w, h);
    lv_obj_set_style_border_width(obj, look->pill ? 1 : 2, 0);
    lv_obj_set_style_border_color(obj, lv_color_hex(look->tones[tone]), 0);
    return obj;
}

void ui_box(int x, int y, int w, int h, enum ui_tone tone)
{
    lv_obj_set_style_radius(outline(x, y, w, h, tone), look->radius, 0);
}

void ui_dots(int y, int filled, int total)
{
    int size = 16, gap = total > 6 ? 8 : 14, x = (UI_W - total*(size + gap) + gap) / 2;
    for (int i = 0; i < total; ++i, x += size + gap) {
        lv_obj_t *dot = i < filled ? fill(x, y, size, size, look->tones[UI_ACCENT]) : outline(x, y, size, size, UI_ACCENT);
        lv_obj_set_style_radius(dot, look->pill ? size/2 : 0, 0);
    }
}

bool ui_digits_key(char *digits, int max, enum handset_key key)
{
    int n = (int)strlen(digits);
    if ((key == HS_BACK || key == HS_RIGHT_SOFT) && n) digits[n - 1] = 0;
    else if (key >= HS_DIGIT_0 && key <= HS_DIGIT_9 && n < max) {
        digits[n] = (char)('0' + key - HS_DIGIT_0);
        digits[n + 1] = 0;
    } else return false;
    return true;
}

static void bar(int x, int y, int w, int h, int value, int max, uint32_t ink)
{
    if (value < 0) value = 0;
    if (value > max) value = max;
    if (look->pill) {
        lv_obj_set_style_radius(fill(x, y, w, h, 0x4a4a4a), h/2, 0);
        int on = w * value / max;
        if (on) lv_obj_set_style_radius(fill(x, y, on < h ? h : on, h, ink), h/2, 0);
        return;
    }
    lv_obj_t *frame = box(x, y, w, h);
    lv_obj_set_style_border_width(frame, 2, 0);
    lv_obj_set_style_border_color(frame, lv_color_hex(ink), 0);
    if (value) fill(x+4, y+4, (w-8) * value / max, h-8, ink);
}

void ui_bar(int x, int y, int w, int h, int value, int max) { bar(x, y, w, h, value, max, look->tones[UI_ACCENT]); }

static void icon(int x, int y, enum ui_size size, enum ui_icon id, uint32_t colour)
{
    if (id < 0 || id >= UI_ICONS) return;
    const lv_font_t *font = look->icons[size];
    unsigned code = 0xE000 + id;
    char text[4] = { (char)(0xE0 | code >> 12), (char)(0x80 | (code >> 6 & 63)), (char)(0x80 | (code & 63)), 0 };
    label(x, y, font->line_height + 2, font->line_height, UI_LEFT, font, colour, text, LV_LABEL_LONG_MODE_CLIP);
}

void ui_icon(int x, int y, enum ui_size size, enum ui_icon id, enum ui_tone tone)
{
    icon(x, y, size, id, look->tones[tone]);
}

void ui_qr(int x, int y, int size, const char *text)
{
    fill(x, y, size, size, 0xffffff);
    lv_obj_t *code = lv_qrcode_create(lv_screen_active());
    lv_qrcode_set_size(code, size - 16);
    lv_qrcode_set_dark_color(code, lv_color_hex(0));
    lv_qrcode_set_light_color(code, lv_color_hex(0xffffff));
    lv_qrcode_update(code, text, strlen(text));
    lv_obj_set_pos(code, x + 8, y + 8);
}

void ui_image(int x, int y, int w, int h, const uint16_t *rgb565)
{
    static lv_image_dsc_t picture;
    picture = (lv_image_dsc_t){
        .header = { .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565, .w = (uint32_t)w, .h = (uint32_t)h,
                    .stride = (uint32_t)w * 2 },
        .data_size = (uint32_t)(w * h) * 2, .data = (const uint8_t *)rgb565
    };
    lv_obj_t *obj = lv_image_create(lv_screen_active());
    lv_image_set_src(obj, &picture);
    lv_obj_set_pos(obj, x, y);
}

// Titles and softkeys take the theme's case. Leave UTF-8 letters alone.
static const char *cased(char *buffer, size_t size, const char *text)
{
    if (!look->caps) return text;
    snprintf(buffer, size, "%s", text);
    for (char *c = buffer; *c; ++c)
        if (*c >= 'a' && *c <= 'z') *c -= 'a' - 'A';
    return buffer;
}

static int battery_icon(int right)
{
    const struct ui_status *s = &ui_status;
    int x = right - 23, y = 9;
    bool low = s->battery >= 0 && s->battery <= 15 && !s->charging;
    uint32_t ink = look->tones[low ? UI_ALERT : UI_ACCENT];
    lv_obj_t *shell = box(x, y, 21, 11);
    lv_obj_set_style_border_width(shell, 1, 0);
    lv_obj_set_style_border_color(shell, lv_color_hex(ink), 0);
    lv_obj_set_style_radius(shell, look->pill ? 3 : 0, 0);
    fill(x + 21, y + 3, 2, 5, ink);
    if (s->battery < 0) return x - 7;
    int level = (17 * s->battery + 99) / 100;
    if (level > 0) fill(x + 2, y + 2, level > 17 ? 17 : level, 7, ink);
    if (s->charging) {
        // A bolt cut out of the level, one box per row.
        static const uint8_t bolt[] = {0x18, 0x30, 0x7c, 0x3e, 0x0c, 0x18, 0x10};
        for (int row = 0; row < COUNT(bolt); ++row) {
            int first = __builtin_clz(bolt[row]) - 24, last = 7 - __builtin_ctz(bolt[row]);
            fill(x + 6 + first, y + 2 + row, last - first + 1, 1, x + 6 + first < x + 2 + level ? look->tones[UI_BG] : ink);
        }
    }
    return x - 7;
}

void ui_title(const char *title)
{
    char text[40];
    if (title_label) lv_label_set_text(title_label, cased(text, sizeof text, title));
}

static void status_bar(const char *title)
{
    title_label = NULL;
    const struct ui_status *s = &ui_status;
    int x = UI_W - 8;
    if (s->notice) {
        enum ui_tone tone = s->notice_alert ? UI_ALERT : UI_ACCENT;
        int w = ui_width(UI_SMALL, s->notice);
        if (w > 150) w = 150;
        ui_text(x - w, (UI_TOP - ui_height(UI_SMALL)) / 2, w, UI_RIGHT, UI_SMALL, tone, s->notice);
        x -= w + 8;
    } else {
        x = battery_icon(x);
        if (s->flight) {
            int size = look->icons[UI_S]->line_height;
            ui_icon(x - size, 14 - size/2, UI_S, UI_ICON_FLIGHT, UI_ACCENT);
            x -= size + 6;
        } else {
            for (int i = 3; i >= 0; --i) {
                int h = 3*i + 3;
                // An outline base keeps an empty bar visible in one colour.
                if (i < s->signal) fill(x - 3, 20 - h, 3, h, look->tones[UI_ACCENT]);
                else fill(x - 3, 19, 3, 1, look->tones[UI_ACCENT]);
                x -= 4;
            }
            x -= 3;
            if (s->network) {
                const lv_font_t *font = look->fonts[0][UI_SMALL];
                lv_point_t size;
                lv_text_get_size(&size, s->network, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
                label(x - size.x, (UI_TOP - font->line_height)/2 + 1, size.x + 1, font->line_height, UI_LEFT, font,
                      look->tones[UI_ACCENT], s->network, LV_LABEL_LONG_MODE_CLIP);
                x -= size.x + 6;
            }
        }
        const struct { bool on; enum ui_icon icon; } extra[] = {
            { s->torch, UI_ICON_TORCH }, { s->wifi >= 0, UI_ICON_WIFI }, { s->bluetooth, UI_ICON_BLUETOOTH },
            { s->silent, UI_ICON_BELL_OFF }, { s->alarm, UI_ICON_ALARM }
        };
        int size = look->icons[UI_S]->line_height;
        for (int i = 0; i < COUNT(extra); ++i) {
            if (!extra[i].on) continue;
            ui_icon(x - size, 14 - size/2, UI_S, extra[i].icon, UI_ACCENT);
            x -= size + 5;
        }
    }
    if (title) {
        char text[40];
        int h = ui_height(UI_BOLD);
        title_label = label(UI_PAD - 2, (UI_TOP - h) / 2, x - UI_PAD, h, UI_LEFT, font_of(UI_BOLD),
                            look->tones[UI_ACCENT], cased(text, sizeof text, title), LV_LABEL_LONG_MODE_DOTS);
    } else {
        for (int y = 0; y < COUNT(logo_rows); ++y)
            for (int from = 0; logo_rows[y][from]; ++from) {
                if (logo_rows[y][from] == ' ') continue;
                int n = 1;
                while (logo_rows[y][from + n] && logo_rows[y][from + n] != ' ') ++n;
                fill(8 + from, 7 + y, n, 1, look->tones[UI_ACCENT]);
                from += n - 1;
            }
    }
    if (look->rules) fill(0, UI_TOP - 2, UI_W, 1, look->tones[UI_LINE]);
}

void ui_begin(bool cover, const char *title)
{
    int h = cover ? UI_COVER_H : UI_H;
    on_cover = cover;
    if (lv_display_get_vertical_resolution(display) != h) lv_display_set_resolution(display, UI_W, h);
    lv_obj_t *root = lv_screen_active();
    lv_obj_clean(root);
    lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root, lv_color_hex(look->tones[UI_BG]), 0);
    status_bar(title);
}

void ui_end(void)
{
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(display);
}

// White on black before any theme is known.
void ui_splash(const char *caption, int x, bool cursor)
{
    if (lv_display_get_vertical_resolution(display) != UI_H) lv_display_set_resolution(display, UI_W, UI_H);
    lv_obj_t *root = lv_screen_active();
    lv_obj_clean(root);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root, lv_color_hex(0), 0);
    label(x, UI_H - 35, UI_W - x, vt323_18.line_height, UI_LEFT, &vt323_18, 0xb5b5b5, caption, LV_LABEL_LONG_MODE_CLIP);
    if (cursor) fill(x + 7*(int)strlen(caption) + 5, UI_H - 32, 7, 12, 0xffffff);
    ui_end();
    openflip_mark(pixels, UI_W, 138, 4, 0xffff);
}

void ui_keys(const char *left, const char *centre, const char *right)
{
    char text[32];
    int y = UI_BOTTOM + (UI_H - UI_BOTTOM - ui_height(UI_SMALL)) / 2;
    if (look->rules) fill(0, UI_BOTTOM + 1, UI_W, 1, look->tones[UI_LINE]);
    if (left) ui_text(8, y, 76, UI_LEFT, UI_SMALL, UI_ACCENT, cased(text, sizeof text, left));
    if (right) ui_text(156, y, 76, UI_RIGHT, UI_SMALL, UI_ACCENT, cased(text, sizeof text, right));
    if (!centre) return;
    enum ui_font bold = UI_SMALL;
    const lv_font_t *font = look->caps || look->rules ? (large ? &ui_ink_20b : &ui_ink_16b) : font_of(bold);
    label(66, y, 108, font->line_height, UI_CENTRE, font, look->tones[UI_INK], cased(text, sizeof text, centre),
          LV_LABEL_LONG_MODE_DOTS);
}

void ui_note(const char *text)
{
    int w = UI_W - 2*UI_PAD, h = ui_para_height(w, UI_SMALL, text) + 16, y = UI_BOTTOM - h;
    ui_fill(0, y, UI_W, h, UI_BG);
    ui_fill(0, y, UI_W, 1, UI_ACCENT);
    ui_para(UI_PAD, y + 8, w, UI_CENTRE, UI_SMALL, UI_INK, text);
}

void ui_empty(enum ui_icon id, const char *title, const char *detail)
{
    int bottom = on_cover ? UI_COVER_H : UI_BOTTOM, w = UI_W - 4*UI_PAD;
    int text = ui_para_height(w, UI_BODY, title), more = detail ? ui_para_height(w, UI_SMALL, detail) + 8 : 0;
    int y = UI_TOP + (bottom - UI_TOP - 36 - 14 - text - more) / 2;
    ui_icon((UI_W - 36) / 2, y, UI_L, id, UI_ACCENT);
    y = ui_para(2*UI_PAD, y + 50, w, UI_CENTRE, UI_BODY, UI_INK, title);
    if (detail) ui_para(2*UI_PAD, y + 8, w, UI_CENTRE, UI_SMALL, UI_MUTED, detail);
}

void ui_confirm(enum ui_icon id, const char *question, const char *detail)
{
    ui_empty(id, question, detail);
}

bool ui_list_key(struct ui_list *l, enum handset_key key)
{
    if (l->count < 1 || (key != HS_UP && key != HS_DOWN)) return false;
    l->selected = (l->selected + (key == HS_DOWN ? 1 : l->count - 1)) % l->count;
    return true;
}

static void mark(int right, int middle, enum ui_mark m, uint32_t ink, uint32_t under)
{
    if (m == UI_ON || m == UI_OFF) {
        bool on = m == UI_ON;
        int x = right - 30, y = middle - 8;
        if (look->pill) {
            lv_obj_set_style_radius(fill(x, y, 30, 16, on ? 0xf4f4f4 : 0x4a4a4a), 8, 0);
            lv_obj_set_style_radius(fill(on ? x + 16 : x + 2, y + 2, 12, 12, on ? 0x101010 : 0xb8b8b8), 6, 0);
            return;
        }
        if (on) fill(x, y, 30, 16, ink);
        lv_obj_t *frame = box(x, y, 30, 16);
        lv_obj_set_style_border_width(frame, 2, 0);
        lv_obj_set_style_border_color(frame, lv_color_hex(ink), 0);
        fill(on ? x + 16 : x + 4, y + 4, 10, 8, on ? under : ink);
    } else if (m == UI_CHOSEN) icon(right - 24, middle - 12, UI_M, UI_ICON_CHECK, ink);
    else if (m == UI_MORE) icon(right - 20, middle - 12, UI_M, UI_ICON_MORE, ink);
}

void ui_list_draw_in(struct ui_list *l, int lines, int top, int bottom,
                     void (*row)(int i, struct ui_row *out, void *ctx), void *ctx)
{
    int step = lines > 1 ? (large ? 65 : 52) : (large ? 43 : 37);
    int visible = (bottom - top) / step;
    if (l->count < 1 || visible < 1) return;
    if (l->selected >= l->count) l->selected = l->count - 1;
    if (l->selected < -1) l->selected = 0;
    // Keep the next row in view so that the list shows where it goes.
    int margin = visible > 2;
    if (l->first > l->selected - margin) l->first = l->selected - margin;
    if (l->first < l->selected + margin - visible + 1) l->first = l->selected + margin - visible + 1;
    if (l->first > l->count - visible) l->first = l->count - visible;
    if (l->first < 0) l->first = 0;
    bool scroll = l->count > visible;
    int right = UI_W - (scroll ? 7 : 0);
    for (int i = l->first; i < l->count && i < l->first + visible; ++i) {
        struct ui_row r = { .icon = UI_ICON_NONE };
        row(i, &r, ctx);
        bool on = i == l->selected;
        int y = top + (i - l->first) * step;
        uint32_t under = look->tones[on ? UI_SELECT : UI_BG];
        uint32_t ink = look->tones[on ? UI_ON_SELECT : r.dim ? UI_MUTED : UI_INK];
        uint32_t soft = look->tones[on ? UI_ON_SELECT : UI_MUTED];
        if (on && look->pill) {
            lv_obj_set_style_radius(fill(4, y + 1, right - 8, step - 2, under), look->radius, 0);
            soft = 0xc4c4c4;
        } else if (on) fill(0, y, right, step, under);
        else if (look->rules && lines > 1 && i + 1 < l->count && i + 1 != l->selected)
            fill(UI_PAD, y + step - 1, right - 2*UI_PAD, 1, look->tones[UI_LINE]);
        int x = UI_PAD, edge = right - UI_PAD;
        if (r.icon != UI_ICON_NONE) {
            icon(x, y + (step - 24)/2, UI_M, r.icon, ink);
            x += 34;
        }
        if (r.mark != UI_NO_MARK && r.mark != UI_NOT_CHOSEN) {
            mark(edge, y + step/2, r.mark, ink, under);
            edge -= r.mark == UI_MORE ? 24 : r.mark == UI_CHOSEN ? 28 : 38;
        }
        int body = ui_height(UI_BODY), small = ui_height(UI_SMALL);
        int ty = lines > 1 && r.detail ? y + (step - body - small - 2)/2 : y + (step - body)/2;
        if (r.tag && *r.tag) {
            int w = ui_width(UI_SMALL, r.tag), limit = (edge - x) * 3/5;
            if (w > limit) w = limit;
            label(edge - w, ty + (body - small)/2 + 1, w + 1, small, UI_RIGHT, font_of(UI_SMALL), soft, r.tag,
                  LV_LABEL_LONG_MODE_DOTS);
            edge -= w + 8;
        }
        if (r.max > 0) {
            bar(edge - 72, y + step/2 - 6, 72, 12, r.level, r.max, ink);
            edge -= 80;
        }
        label(x, ty, edge - x, body, UI_LEFT, font_of(r.strong || on ? UI_BOLD : UI_BODY), ink, r.text,
              LV_LABEL_LONG_MODE_DOTS);
        if (lines > 1 && r.detail)
            label(x, ty + body + 2, (r.mark ? edge : right - UI_PAD) - x, small, UI_LEFT, font_of(UI_SMALL), soft,
                  r.detail, LV_LABEL_LONG_MODE_DOTS);
    }
    if (scroll) {
        int h = bottom - top, size = h * visible / l->count;
        fill(UI_W - 4, top, 1, h, look->tones[UI_LINE]);
        fill(UI_W - 5, top + (h - size) * l->first / (l->count - visible), 3, size, look->tones[UI_ACCENT]);
    }
}

void ui_list_draw(struct ui_list *l, int lines, void (*row)(int i, struct ui_row *out, void *ctx), void *ctx)
{
    ui_list_draw_in(l, lines, UI_TOP, UI_BOTTOM, row, ctx);
}

// Nokia order first, then accented letters of the same key.
static const char *const groups[] = {
    " \n", ".,?!'1-@/:;()\"", "abc2\u00e0\u00e1\u00e2\u00e3\u00e4\u00e5\u00e6\u00e7", "def3\u00e8\u00e9\u00ea\u00eb\u00f0",
    "ghi4\u00ec\u00ed\u00ee\u00ef", "jkl5", "mno6\u00f1\u00f2\u00f3\u00f4\u00f5\u00f6\u00f8", "pqrs7\u00df",
    "tuv8\u00f9\u00fa\u00fb\u00fc", "wxyz9\u00fd\u00fe"
};
static const char *const symbols[] = {
    ".", ",", "?", "!", "'", "\"", "-", "_", "@", "#", "/", ":", ";", "(", ")", "&",
    "+", "=", "*", "%", "$", "\u00a3", "\u20ac", "~", "<", ">", "[", "]", "{", "}", "\\", "|",
    "^", "`", "\u00b0", "\u2022"
};
enum { SYMBOL_COLS = 9 };

static int letter_size(const char *c)
{
    unsigned char lead = (unsigned char)*c;
    return !lead ? 0 : lead < 0x80 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
}

// The pending letter in the current case, as a string.
static void candidate(const struct ui_editor *e, char out[5])
{
    const char *at = groups[e->pending - HS_DIGIT_0];
    for (int i = 0; i < e->choice; ++i) at += letter_size(at);
    int n = letter_size(at);
    memcpy(out, at, n);
    out[n] = 0;
    if (e->mode != UI_UPPER && e->mode != UI_ABC_ONCE) return;
    if (n == 1 && *out >= 'a' && *out <= 'z') *out -= 'a' - 'A';
    if (n == 2 && (unsigned char)out[0] == 0xc3 && (unsigned char)out[1] >= 0xa0) out[1] -= 0x20;
}

static bool insert(struct ui_editor *e, const char *text)
{
    int n = (int)strlen(text), length = (int)strlen(e->text);
    if (length + n >= e->size) {
        e->error = "No more room";
        return false;
    }
    memmove(e->text + e->cursor + n, e->text + e->cursor, length - e->cursor + 1);
    memcpy(e->text + e->cursor, text, n);
    e->cursor += n;
    // A capital starts a sentence. # can still change either case.
    if (e->mode == UI_ABC_ONCE && *text != ' ' && *text != '\n') e->mode = UI_LOWER;
    else if (e->mode == UI_LOWER && e->multiline && e->cursor > 1 && strchr(" \n", e->text[e->cursor-1]) &&
             strchr(".!?\n", e->text[e->cursor-2])) e->mode = UI_ABC_ONCE;
    return true;
}

static void commit(struct ui_editor *e)
{
    if (!e->pending) return;
    char c[5];
    candidate(e, c);
    e->pending = HS_NONE;
    insert(e, c);
}

// The key may still be down.
static void settle(struct ui_editor *e)
{
    enum handset_key key = e->pending;
    commit(e);
    e->done = e->error ? HS_NONE : key;
}

void ui_editor_open(struct ui_editor *e, char *text, int size)
{
    *e = (struct ui_editor){ .text = text, .size = size, .cursor = (int)strlen(text), .symbol = -1,
                             .mode = *text ? UI_LOWER : UI_ABC_ONCE };
}

static bool erase(struct ui_editor *e)
{
    if (e->pending) {
        e->pending = HS_NONE;
        return true;
    }
    if (!e->cursor) return false;
    int from = e->cursor - 1;
    while (from > 0 && ((unsigned char)e->text[from] & 0xc0) == 0x80) --from;
    memmove(e->text + from, e->text + e->cursor, strlen(e->text + e->cursor) + 1);
    e->cursor = from;
    if (!*e->text && e->mode == UI_LOWER && !e->secret) e->mode = UI_ABC_ONCE;
    return true;
}

enum ui_edit ui_editor_key(struct ui_editor *e, enum handset_key key, int64_t now)
{
    e->error = NULL;
    if (e->symbol >= 0) {
        int count = COUNT(symbols), step = key == HS_UP ? -SYMBOL_COLS : key == HS_DOWN ? SYMBOL_COLS :
                    key == HS_LEFT ? -1 : key == HS_RIGHT ? 1 : 0;
        if (step) e->symbol = (e->symbol + step + count) % count;
        else if (key == HS_OK) { insert(e, symbols[e->symbol]); e->symbol = -1; }
        else if (key == HS_LEFT_SOFT || key == HS_BACK || key == HS_STAR || key == HS_RIGHT_SOFT) e->symbol = -1;
        else return UI_EDIT_IGNORED;
        return UI_EDIT_CHANGED;
    }
    if (e->pending && key == e->pending && now < e->due) {
        const char *at = groups[key - HS_DIGIT_0];
        for (int i = 0; i <= e->choice; ++i) at += letter_size(at);
        e->choice = !*at || (*at == '\n' && !e->multiline) ? 0 : e->choice + 1;
        e->due = now + KEY_TAP_MS;
        return UI_EDIT_CHANGED;
    }
    if (key >= HS_HOLD_0 && key <= HS_HOLD_9) {
        // The digit takes the place of what the press wrote.
        enum handset_key tapped = key - HS_HOLD_0 + HS_DIGIT_0;
        if (e->digits) return UI_EDIT_IGNORED;
        if (e->pending == tapped && e->choice) --e->choice; // That one was settled before the press
        else if (e->pending == tapped) e->pending = HS_NONE;
        else if (e->done == tapped) erase(e);
        commit(e);
        e->done = HS_NONE;
        insert(e, (char[]){ (char)('0' + key - HS_HOLD_0), 0 });
        return UI_EDIT_CHANGED;
    }
    e->done = HS_NONE;
    if (key == HS_LEFT_SOFT) return UI_EDIT_CANCEL;
    if (key == HS_BACK || key == HS_RIGHT_SOFT)
        return erase(e) || key == HS_RIGHT_SOFT ? UI_EDIT_CHANGED : UI_EDIT_CANCEL;
    bool waiting = e->pending != HS_NONE;
    commit(e);
    if (key == HS_OK) return UI_EDIT_DONE;
    if (key >= HS_DIGIT_0 && key <= HS_DIGIT_9 && e->digits) insert(e, (char[]){ (char)('0' + key - HS_DIGIT_0), 0 });
    else if (key >= HS_DIGIT_0 && key <= HS_DIGIT_9) {
        e->pending = key;
        e->choice = 0;
        e->due = now + KEY_TAP_MS;
        // Without lines there is nothing but the space on this key.
        if (key == HS_DIGIT_0 && !e->multiline) settle(e);
    } else if (key == HS_HASH && !e->digits) e->mode = e->mode == UI_LOWER ? UI_UPPER : UI_LOWER;
    else if (key == HS_STAR) e->symbol = 0;
    else if (key == HS_LEFT || key == HS_RIGHT) {
        // Right accepts the letter in hand before it moves past anything.
        if (waiting && key == HS_RIGHT) return UI_EDIT_CHANGED;
        if (key == HS_RIGHT) e->cursor += letter_size(e->text + e->cursor);
        else if (e->cursor) do --e->cursor;
            while (e->cursor && ((unsigned char)e->text[e->cursor] & 0xc0) == 0x80);
    } else return waiting ? UI_EDIT_CHANGED : UI_EDIT_IGNORED;
    return UI_EDIT_CHANGED;
}

int64_t ui_editor_due(const struct ui_editor *e) { return e->pending ? e->due : 0; }

bool ui_editor_tick(struct ui_editor *e, int64_t now)
{
    if (!e->pending || now < e->due) return false;
    settle(e);
    return true;
}

bool ui_editor_holds(const struct ui_editor *e) { return !e->digits && e->symbol < 0; }

void ui_editor_draw(const struct ui_editor *e, int y, int h)
{
    static char shown[1024];
    char pending[5] = {0};
    if (e->pending) candidate(e, pending);
    if (*pending == '\n') strcpy(pending, "\u2193");
    int at, n = 0;
    if (e->secret) {
        for (const char *c = e->text; *c && n < (int)sizeof shown - 8; c += letter_size(c)) shown[n++] = '*';
        at = 0;
        for (int i = 0; i < e->cursor; i += letter_size(e->text + i)) ++at;
        shown[n] = 0;
    } else {
        n = snprintf(shown, sizeof shown - 8, "%s", e->text);
        if (n > (int)sizeof shown - 9) n = (int)sizeof shown - 9;
        at = e->cursor < n ? e->cursor : n;
    }
    int extra = (int)strlen(pending), row = ui_height(UI_BODY);
    memmove(shown + at + extra, shown + at, n - at + 1);
    memcpy(shown + at, pending, extra);

    lv_obj_t *field = box(8, y, UI_W - 16, h);
    lv_obj_set_style_bg_opa(field, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(field, lv_color_hex(look->tones[UI_FIELD]), 0);
    lv_obj_set_style_radius(field, look->radius, 0);
    lv_obj_set_style_border_width(field, look->pill ? 1 : 2, 0);
    lv_obj_set_style_border_color(field, lv_color_hex(look->pill ? 0x5a5a5a : look->tones[UI_ACCENT]), 0);
    lv_obj_remove_flag(field, LV_OBJ_FLAG_SCROLLABLE);
    int inner = UI_W - 16 - 16;
    lv_obj_t *text = lv_label_create(field);
    lv_obj_set_style_text_font(text, font_of(UI_BODY), 0);
    lv_obj_set_style_text_color(text, lv_color_hex(look->tones[UI_INK]), 0);
    lv_obj_set_style_text_line_space(text, 2, 0);
    if (e->multiline) lv_obj_set_width(text, inner);
    lv_label_set_text(text, shown);
    lv_obj_update_layout(text);
    // Count letters up to the cursor. LVGL reports where each one starts.
    uint32_t letter = 0;
    for (int i = 0; i < at; i += letter_size(shown + i)) ++letter;
    lv_point_t from, to;
    lv_label_get_letter_pos(text, letter, &from);
    lv_label_get_letter_pos(text, letter + !!extra, &to);
    int room = h - 12, top = e->multiline ? 6 : (h - row)/2, left = 7;
    if (e->multiline && from.y + row > room) top -= from.y + row - room;
    if (!e->multiline && from.x > inner - 14) left -= from.x - inner + 14;
    lv_obj_set_pos(text, left, top);
    lv_obj_t *cursor = lv_obj_create(field);
    lv_obj_remove_style_all(cursor);
    lv_obj_set_style_bg_opa(cursor, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(cursor, lv_color_hex(look->tones[UI_ACCENT]), 0);
    if (extra) {
        // Invert the letter in hand: it is not final yet.
        int w = to.y == from.y && to.x > from.x ? to.x - from.x : ui_width(UI_BODY, pending);
        lv_obj_set_pos(cursor, left + from.x - 1, top + from.y);
        lv_obj_set_size(cursor, w + 2, row);
        lv_obj_t *c = lv_label_create(cursor);
        lv_obj_set_pos(c, 1, 0);
        lv_obj_set_style_text_font(c, font_of(UI_BODY), 0);
        lv_obj_set_style_text_color(c, lv_color_hex(look->tones[UI_BG]), 0);
        lv_label_set_text(c, pending);
    } else {
        lv_obj_set_pos(cursor, left + from.x, top + from.y + 1);
        lv_obj_set_size(cursor, 2, row - 2);
    }
    if (e->symbol < 0) return;
    int rows = (COUNT(symbols) + SYMBOL_COLS - 1) / SYMBOL_COLS, size = 26, gy = UI_BOTTOM - rows*size - 6;
    fill(0, gy - 6, UI_W, UI_BOTTOM - gy + 6, look->tones[UI_BG]);
    for (int i = 0; i < COUNT(symbols); ++i) {
        int sx = 3 + i % SYMBOL_COLS * size, sy = gy + i / SYMBOL_COLS * size;
        bool on = i == e->symbol;
        if (on) lv_obj_set_style_radius(fill(sx, sy, size, size, look->tones[UI_SELECT]), look->radius/2, 0);
        ui_text(sx, sy + (size - row)/2, size, UI_CENTRE, UI_BODY, on ? UI_ON_SELECT : UI_INK, symbols[i]);
    }
}

void ui_editor_hint(const struct ui_editor *e, int y)
{
    static const char *const modes[] = { "Abc", "abc", "ABC" };
    if (e->symbol >= 0) return;
    if (e->error) {
        ui_text(UI_PAD, y, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, UI_ALERT, e->error);
        return;
    }
    ui_text(UI_W - UI_PAD - 80, y, 80, UI_RIGHT, UI_SMALL, UI_MUTED, e->digits ? "* .+-" : "* .,?!");
    if (e->digits) return;
    char text[24];
    snprintf(text, sizeof text, "# %s", modes[e->mode]);
    ui_text(UI_PAD, y, 60, UI_LEFT, UI_SMALL, UI_MUTED, text);
    if (e->tight) {
        ui_text(80, y, UI_W - 160, UI_CENTRE, UI_SMALL, UI_MUTED, "Hold 0-9");
        return;
    }
    if (y + 2*ui_height(UI_SMALL) + 8 > UI_BOTTOM) return; // A long text needs the room
    ui_text(UI_PAD, y + ui_height(UI_SMALL) + 8, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, UI_MUTED, "Hold a key for its number");
}
