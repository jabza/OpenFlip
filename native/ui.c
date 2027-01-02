// The drawing kit in ui.h. LVGL lays out and blends, this file decides how
// each theme looks. A frame is built from scratch: screens are small, redraws
// are rare and a screen never has to undo what the last one left behind.
#include "ui.h"
#include "lang.h"
#include "phone/phone.h"
#include "platform.h"
#include "words.h"
#include <lvgl.h>
#include <src/libs/qrcode/qrcodegen.h>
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

void (*ui_watch)(const char *text, bool cut);

// A text that ends in dots, or a word that is broken in two
static bool too_long(const lv_font_t *font, const char *text, int w, lv_label_long_mode_t mode)
{
    lv_point_t size;
    bool word = mode == LV_LABEL_LONG_MODE_WRAP;
    if (mode == LV_LABEL_LONG_MODE_CLIP) return false;
    for (size_t n; *text; text += n + (text[n] != 0)) {
        char part[256];
        n = word ? strcspn(text, " \n") : strlen(text);
        snprintf(part, sizeof part, "%.*s", (int)n, text);
        lv_text_get_size(&size, part, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (size.x > w) return true;
    }
    return false;
}

// The plain size is better than a large text with its end cut off.
static const lv_font_t *fitting(const lv_font_t *font, const char *text, int w)
{
    if (!large || !too_long(font, text, w, LV_LABEL_LONG_MODE_DOTS)) return font;
    const lv_font_t *plain = font == &ui_ink_20b ? &ui_ink_16b : font;
    for (int i = 0; i < UI_FONTS; ++i) if (look->fonts[1][i] == font) plain = look->fonts[0][i];
    return too_long(plain, text, w, LV_LABEL_LONG_MODE_DOTS) ? font : plain;
}

static lv_obj_t *label(int x, int y, int w, int h, enum ui_align align, const lv_font_t *font, uint32_t colour,
                       const char *text, lv_label_long_mode_t mode)
{
    if (mode == LV_LABEL_LONG_MODE_DOTS && h == font->line_height) {
        const lv_font_t *own = font;
        font = fitting(own, text, w);
        y += (own->line_height - font->line_height) / 2;
    }
    static const lv_text_align_t aligns[] = { LV_TEXT_ALIGN_LEFT, LV_TEXT_ALIGN_CENTER, LV_TEXT_ALIGN_RIGHT };
    lv_obj_t *obj = lv_label_create(lv_screen_active());
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_align(obj, aligns[align], 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(colour), 0);
    lv_label_set_long_mode(obj, mode);
    lv_label_set_text(obj, text);
    if (ui_watch) ui_watch(text, too_long(font, text, w, mode));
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

int ui_row_bytes(int w, enum ui_font font, const char *text)
{
    const unsigned char *s = (const unsigned char *)text;
    int n = 0, space = 0, width = 0;
    while (s[n] && s[n] != '\n') {
        int size = s[n] < 0xC0 ? 1 : s[n] < 0xE0 ? 2 : s[n] < 0xF0 ? 3 : 4;
        uint32_t letter = size == 1 ? s[n] : s[n] & (0x7F >> size);
        for (int i = 1; i < size; ++i) {
            if ((s[n + i] & 0xC0) != 0x80) size = i;
            else letter = letter << 6 | (s[n + i] & 0x3F);
        }
        width += lv_font_get_glyph_width(font_of(font), letter, 0);
        if (width > w && s[n] != ' ' && n) return space ? space : n;
        if (s[n] == ' ') space = n;
        n += size;
    }
    while (n && s[n - 1] == ' ') --n;
    return n;
}

int ui_para(int x, int y, int w, enum ui_align align, enum ui_font font, enum ui_tone tone, const char *text)
{
    if (!text || !*text) return y;
    int h = ui_para_height(w, font, text), bottom = on_cover ? UI_COVER_H : UI_BOTTOM;
    if (large && h > bottom - y) {
        large = false;
        y = ui_para(x, y, w, align, font, tone, text);
        large = true;
        return y;
    }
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

void ui_notches(int y)
{
    enum { R = 7 };
    for (int i = 0; i < 2; ++i) lv_obj_set_style_radius(fill(i * UI_W - R, y - R, 2*R, 2*R, look->tones[UI_BG]), LV_RADIUS_CIRCLE, 0);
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

static lv_obj_t *icon(int x, int y, enum ui_size size, enum ui_icon id, uint32_t colour)
{
    if (id < 0 || id >= UI_ICONS) return NULL;
    const lv_font_t *font = look->icons[size];
    unsigned code = 0xE000 + id;
    char text[4] = { (char)(0xE0 | code >> 12), (char)(0x80 | (code >> 6 & 63)), (char)(0x80 | (code & 63)), 0 };
    return label(x, y, font->line_height + 2, font->line_height, UI_LEFT, font, colour, text, LV_LABEL_LONG_MODE_CLIP);
}

void ui_icon(int x, int y, enum ui_size size, enum ui_icon id, enum ui_tone tone)
{
    icon(x, y, size, id, look->tones[tone]);
}

int ui_qr(const char *text)
{
    enum { QUIET = 2 }; // Dots that stay white around it
    fill(0, 0, UI_W, UI_W, 0xffffff);
    int version = qrcodegen_getMinFitVersion(qrcodegen_Ecc_MEDIUM, strlen(text));
    if (version <= 0) return UI_W;
    int dots = qrcodegen_version2size(version), size = UI_W / (dots + 2*QUIET) * dots;
    lv_obj_t *code = lv_qrcode_create(lv_screen_active());
    lv_qrcode_set_size(code, size);
    lv_qrcode_set_dark_color(code, lv_color_hex(0));
    lv_qrcode_set_light_color(code, lv_color_hex(0xffffff));
    lv_qrcode_update(code, text, strlen(text));
    lv_obj_set_pos(code, (UI_W - size)/2, (UI_W - size)/2);
    return UI_W + (large ? 0 : 3);
}

static lv_image_dsc_t pictures[16];
static int picture_count;
static bool whole;

static lv_obj_t *image(int x, int y, int w, int h, const uint16_t *rgb565)
{
    if (picture_count == COUNT(pictures)) return NULL;
    lv_image_dsc_t *picture = &pictures[picture_count++];
    *picture = (lv_image_dsc_t){
        .header = { .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565, .w = (uint32_t)w, .h = (uint32_t)h,
                    .stride = (uint32_t)w * 2 },
        .data_size = (uint32_t)(w * h) * 2, .data = (const uint8_t *)rgb565
    };
    lv_obj_t *obj = lv_image_create(lv_screen_active());
    lv_image_set_src(obj, picture);
    lv_obj_set_pos(obj, x, y);
    return obj;
}

static uint16_t rgb565_of(uint32_t c) { return (uint16_t)((c >> 8 & 0xf800) | (c >> 5 & 0x07e0) | (c >> 3 & 0x1f)); }

void ui_tint(int w, int h, uint16_t *p)
{
    // Which of 16 levels of grey still become ink, for each point of a 4 x 4 square
    static const uint8_t order[] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
    bool two = look == &themes[UI_ONE_BIT], real = look == &themes[UI_MINIMAL];
    uint16_t shade[64], ink = rgb565_of(look->tones[UI_INK]), paper = rgb565_of(look->tones[UI_BG]);
    for (unsigned i = 0; i < 64; ++i) {
        // From black through the theme's green to its lightest
        uint32_t mid = look->tones[UI_ACCENT], top = 0xe0ffe0, c = 0;
        for (int s = 0; s < 24; s += 8) {
            unsigned m = mid >> s & 255, l = top >> s & 255;
            c |= (i < 44 ? m * i / 44 : m + (l - m) * (i - 44) / 19) << s;
        }
        shade[i] = rgb565_of(c);
    }
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x, ++p) {
        if (*p == UI_CLEAR) *p = paper;
        if (real || *p == paper) continue;
        unsigned r = *p >> 11, g = *p >> 5 & 63, b = *p & 31, grey = (r*2*77 + g*150 + b*2*29) >> 8;
        *p = !two ? shade[grey > 63 ? 63 : grey] : grey <= order[(y & 3)*4 + (x & 3)]*4U + 2 ? ink : paper;
    }
}

void ui_image(int x, int y, int w, int h, const uint16_t *rgb565) { image(x, y, w, h, rgb565); }

// Two lines, so that it shows on a light picture as well as on a dark one.
void ui_ring(int x, int y, int w, int h)
{
    for (int i = 0; i < 2; ++i) {
        int in = i * 3;
        lv_obj_t *line = box(x + in, y + in, w - 2*in, h - 2*in);
        lv_obj_set_style_border_width(line, i ? 1 : 3, 0);
        lv_obj_set_style_border_color(line, lv_color_hex(look->tones[i ? UI_BG : UI_ACCENT]), 0);
    }
}

void ui_full(int w, int h, const uint16_t *rgb565, bool bars)
{
    if (!bars) fill(0, 0, UI_W, UI_H, 0);
    lv_obj_t *obj = image((UI_W - w) / 2, (UI_H - h) / 2, w, h, rgb565);
    whole = !bars;
    if (!bars || !obj) return;
    // The status bar is there already, and its ground goes between the two.
    lv_obj_move_to_index(fill(0, UI_BOTTOM, UI_W, UI_H - UI_BOTTOM, look->tones[UI_BG]), 0);
    lv_obj_move_to_index(fill(0, 0, UI_W, UI_TOP, look->tones[UI_BG]), 0);
    lv_obj_move_to_index(obj, 0);
}

void ui_bare(void)
{
    fill(0, 0, UI_W, UI_H, look->tones[UI_BG]);
    whole = true;
}

void ui_over(const char *text, bool paused, int value, int max, bool across)
{
    enum { HIGH = 30, EDGE = 10, SIGN = 12 };
    int w = across ? UI_H : UI_W, line = ui_height(UI_BOLD), x = EDGE;
    lv_obj_t *over = fill(across ? UI_W : 0, 0, w, HIGH, 0), *part;
    lv_obj_set_style_bg_opa(over, LV_OPA_70, 0);
    for (int i = 0; paused && i < 2; ++i) lv_obj_set_parent(fill(x + i * 6, 6, 3, 13, 0xffffff), over);
    if (paused) x += SIGN + 6;
    part = label(x, (HIGH - 4 - line) / 2, w - x - EDGE, line, UI_LEFT, font_of(UI_BOLD), 0xffffff, text, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_parent(part, over);
    lv_obj_set_parent(part = fill(EDGE, HIGH - 6, w - 2*EDGE, 3, 0xffffff), over);
    lv_obj_set_style_bg_opa(part, LV_OPA_40, 0);
    if (max > 0) lv_obj_set_parent(fill(EDGE, HIGH - 6, (w - 2*EDGE) * (value < max ? value : max) / max, 3, 0xffffff), over);
    if (!across) return;
    lv_obj_set_style_transform_pivot_x(over, 0, 0);
    lv_obj_set_style_transform_pivot_y(over, 0, 0);
    lv_obj_set_style_transform_rotation(over, 900, 0);
}

int ui_page_end(void) { return whole ? UI_H : UI_BOTTOM; }

static int letter_size(const char *c)
{
    unsigned char lead = (unsigned char)*c;
    return !lead ? 0 : lead < 0x80 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
}

static void capital(char *c)
{
    if (*c >= 'a' && *c <= 'z') *c -= 'a' - 'A';
    unsigned char lead = (unsigned char)c[0], next = (unsigned char)(lead ? c[1] : 0);
    // From U+00E0 on, except for the division sign and y with two dots
    if (lead == 0xc3 && next >= 0xa0 && next != 0xb7 && next != 0xbf) c[1] -= 0x20;
    if (lead != 0xc4 && lead != 0xc5) return;
    // Up to U+017E capitals and small letters take turns. Two stretches begin with
    // a small one, and the dotless i and a few others have no partner here.
    int code = (lead & 31) << 6 | (next & 63);
    bool odd = (code >= 0x139 && code <= 0x148) || (code >= 0x179 && code <= 0x17e);
    if (code == 0x131 || code == 0x138 || code == 0x149 || code == 0x17f || (code & 1) == odd) return;
    --code;
    c[0] = (char)(0xc0 | code >> 6);
    c[1] = (char)(0x80 | (code & 63));
}

// Titles and softkeys take the theme's case.
static const char *cased(char *buffer, size_t size, const char *text)
{
    if (!look->caps) return text;
    snprintf(buffer, size, "%s", text);
    for (char *c = buffer; *c; c += letter_size(c)) capital(c);
    return buffer;
}

static int battery_icon(int right)
{
    const struct ui_status *s = &ui_status;
    int x = right - 23, y = 9;
    bool low = s->battery >= 0 && s->battery <= 15 && !s->charging;
    uint32_t ink = look->tones[s->battery < 0 ? UI_MUTED : low ? UI_ALERT : UI_ACCENT];
    lv_obj_t *shell = box(x, y, 21, 11);
    lv_obj_set_style_border_width(shell, 1, 0);
    lv_obj_set_style_border_color(shell, lv_color_hex(ink), 0);
    lv_obj_set_style_radius(shell, look->pill ? 3 : 0, 0);
    fill(x + 21, y + 3, 2, 5, ink);
    if (s->battery < 0 && !s->charging) {
        // Unknown isn't empty: a question mark, one box per row.
        static const uint8_t ask[] = {0x3c, 0x66, 0x06, 0x0c, 0x18, 0x00, 0x18};
        for (int row = 0; row < COUNT(ask); ++row)
            for (int i = 0; i < 8; ++i) if (ask[row] << i & 0x80) fill(x + 6 + i, y + 2 + row, 1, 1, ink);
        return x - 7;
    }
    int level = s->battery < 0 ? 0 : (17 * s->battery + 99) / 100;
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

// The signs beside the title, from the right. edge[i] is where the first i end.
static struct { lv_obj_t *sign[5]; int edge[6], count; } beside;

void ui_title(const char *title)
{
    if (!title_label) return;
    char text[64];
    title = cased(text, sizeof text, title);
    // The last signs give way to a long title, if that is enough for it.
    const lv_font_t *font = NULL;
    int n = -1;
    for (int size = large; size >= 0 && n < 0; --size) {
        font = look->fonts[size][UI_BOLD];
        for (n = beside.count; n >= 0 && too_long(font, title, beside.edge[n] - UI_PAD, LV_LABEL_LONG_MODE_DOTS);) --n;
    }
    if (n < 0) {
        n = beside.count;
        font = font_of(UI_BOLD);
    }
    for (int i = 0; i < beside.count; ++i) lv_obj_set_flag(beside.sign[i], LV_OBJ_FLAG_HIDDEN, i >= n);
    int w = beside.edge[n] - UI_PAD;
    lv_obj_set_width(title_label, w);
    lv_obj_set_style_text_font(title_label, font, 0);
    lv_label_set_text(title_label, title);
    if (ui_watch) ui_watch(title, too_long(font, title, w, LV_LABEL_LONG_MODE_DOTS));
}

void ui_title_site(const char *site)
{
    char text[64], capitals[64];
    int from = 0, length = (int)strlen(site);
    do snprintf(text, sizeof text, "%s%s", from ? "..." : "", site + from + (from ? strspn(site + from, ".") : 0));
    while (title_label && ++from < length &&
           too_long(look->fonts[0][UI_BOLD], cased(capitals, sizeof capitals, text), beside.edge[0] - UI_PAD, LV_LABEL_LONG_MODE_DOTS));
    ui_title(text);
}

static void status_bar(const char *title)
{
    title_label = NULL;
    beside.count = 0;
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
            beside.edge[beside.count] = x;
            beside.sign[beside.count++] = icon(x - size, 14 - size/2, UI_S, extra[i].icon, look->tones[UI_ACCENT]);
            x -= size + 5;
        }
    }
    if (title) {
        int h = ui_height(UI_BOLD);
        beside.edge[beside.count] = x;
        title_label = label(UI_PAD - 2, (UI_TOP - h) / 2, x - UI_PAD, h, UI_LEFT, font_of(UI_BOLD),
                            look->tones[UI_ACCENT], "", LV_LABEL_LONG_MODE_DOTS);
        ui_title(title);
    } else {
        for (int y = 0; y < COUNT(logo_rows); ++y)
            for (int from = 0; logo_rows[y][from]; ++from) {
                if (logo_rows[y][from] == ' ') continue;
                int n = 1;
                while (logo_rows[y][from + n] && logo_rows[y][from + n] != ' ') ++n;
                fill(8 + from, 7 + y, n, 1, look->tones[UI_ACCENT]);
                from += n - 1;
            }
        // The last signs at the right give way to these.
        int size = look->icons[UI_S]->line_height, at = 8 + LOGO_WIDTH + 8, n = beside.count;
        beside.edge[n] = x;
        while (n && at + s->waiting_count * (size + 5) > beside.edge[n]) lv_obj_add_flag(beside.sign[--n], LV_OBJ_FLAG_HIDDEN);
        for (int i = 0; i < s->waiting_count && at + size <= beside.edge[n]; ++i, at += size + 5)
            ui_icon(at, 14 - size/2, UI_S, s->waiting[i], UI_ACCENT);
    }
    if (look->rules) fill(0, UI_TOP - 2, UI_W, 1, look->tones[UI_LINE]);
}

void ui_begin(bool cover, const char *title)
{
    int h = cover ? UI_COVER_H : UI_H;
    on_cover = cover;
    picture_count = 0;
    whole = false;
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

static const lv_font_t *centre_font(void)
{
    return look->caps || look->rules ? (large ? &ui_ink_20b : &ui_ink_16b) : font_of(UI_SMALL);
}

// Signs in place of a word. The fonts' own plus and minus are too thin and small.
static int sign_width(const char *text)
{
    return (*text == '+' || *text == '-') && !text[1] ? 15 : 0;
}

static int key_width(const char *text)
{
    return sign_width(text) ? sign_width(text) : ui_width(UI_SMALL, text);
}

static void side_key(int x, int w, enum ui_align align, const char *text)
{
    int y = (UI_BOTTOM + UI_H) / 2, sign = sign_width(text);
    if (!sign) ui_text(x, UI_BOTTOM + (UI_H - UI_BOTTOM - ui_height(UI_SMALL)) / 2, w, align, UI_SMALL, UI_ACCENT, text);
    else {
        ui_fill(x, y - 1, sign, 3, UI_ACCENT);
        if (*text == '+') ui_fill(x + sign/2 - 1, y - sign/2, 3, sign, UI_ACCENT);
    }
}

// The centre is a key, or a text that stands between the two others.
static void keys(const char *left, const char *centre, const char *right, bool is_key)
{
    enum { EDGE = 8, GAP = 6, SIDE = 76, ROOM = UI_W - 2*EDGE };
    bool was = large, small = false;
    char text[3][48];
    left = !left ? "" : sign_width(left) ? left : cased(text[0], sizeof *text, T(left));
    centre = !centre ? "" : is_key ? cased(text[1], sizeof *text, T(centre)) : centre;
    right = !right ? "" : sign_width(right) ? right : cased(text[2], sizeof *text, T(right));
    int l = key_width(left), r = key_width(right), c = ui_width(UI_SMALL, centre);
    // Without room for the large size a text takes the plain one first, and then all three do.
    if (large && !is_key && l + c + r + 2*GAP > ROOM) {
        small = true;
        large = false;
        c = ui_width(UI_SMALL, centre);
        large = true;
    }
    if (large && l + c + r + 2*GAP > ROOM) {
        large = false;
        l = key_width(left);
        r = key_width(right);
        c = ui_width(UI_SMALL, centre);
    }
    const lv_font_t *beside = font_of(UI_SMALL);
    int y = UI_BOTTOM + (UI_H - UI_BOTTOM - beside->line_height) / 2;
    // Those at the sides give way first, but each keeps its third.
    if (l + c + r + 2*GAP > ROOM) {
        if (l > SIDE) l = SIDE;
        if (r > SIDE) r = SIDE;
        if (l + c + r + 2*GAP > ROOM) c = ROOM - l - r - 2*GAP;
    }
    if (look->rules) fill(0, UI_BOTTOM + 1, UI_W, 1, look->tones[UI_LINE]);
    side_key(EDGE, l, UI_LEFT, left);
    side_key(UI_W - EDGE - r, r, UI_RIGHT, right);
    if (small) large = false;
    const lv_font_t *font = is_key ? centre_font() : font_of(UI_SMALL);
    large = was;
    if (!*centre) return;
    // A text stands on the same line as the keys, also in another size.
    if (!is_key) y += beside->line_height - beside->base_line - font->line_height + font->base_line;
    // In the middle, unless a neighbour needs the room
    int x = (UI_W - c) / 2, first = l ? EDGE + l + GAP : EDGE, last = UI_W - EDGE - (r ? r + GAP : 0) - c;
    label(x > last ? last : x < first ? first : x, y, c, font->line_height, UI_CENTRE, font, look->tones[UI_INK], centre,
          LV_LABEL_LONG_MODE_DOTS);
}

void ui_keys(const char *left, const char *centre, const char *right) { keys(left, centre, right, true); }
void ui_keys_around(const char *left, const char *text, const char *right) { keys(left, text, right, false); }

void ui_note(const char *text)
{
    text = T(text);
    int w = UI_W - 2*UI_PAD, h = ui_para_height(w, UI_SMALL, text) + 16, y = UI_BOTTOM - h;
    ui_fill(0, y, UI_W, h, UI_BG);
    ui_fill(0, y, UI_W, 1, UI_ACCENT);
    ui_para(UI_PAD, y + 8, w, UI_CENTRE, UI_SMALL, UI_INK, text);
}

void ui_empty(enum ui_icon id, const char *title, const char *detail)
{
    title = T(title);
    int bottom = on_cover ? UI_COVER_H : UI_BOTTOM, w = UI_W - 4*UI_PAD;
    int text = ui_para_height(w, UI_BODY, title), more = detail ? ui_para_height(w, UI_SMALL, detail) + 8 : 0;
    int y = UI_TOP + (bottom - UI_TOP - 36 - 14 - text - more) / 2;
    if (!on_cover && y < UI_TOP + 6) y = UI_TOP + 6; // A detail that is too long gets smaller letters below.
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

bool ui_list_jump(struct ui_list *l, enum handset_key key, bool by_letter, const char *(*name)(int i))
{
    if (l->count < 1 || key < HS_DIGIT_2 || key > HS_DIGIT_9) return false;
    int last = phone_letter(name(l->selected));
    for (int i = 1; i <= l->count; ++i) {
        int at = (l->selected + i) % l->count, first = phone_letter(name(at));
        if ((!by_letter || first != last) && phone_letter_key(first) == '0' + (int)(key - HS_DIGIT_0)) {
            l->selected = at;
            return true;
        }
        last = first;
    }
    return false;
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
    else if (m == UI_HERE) icon(right - 22, middle - 12, UI_M, UI_ICON_PIN, ink);
}

int ui_list_step(int lines) { return lines > 1 ? (large ? 65 : 52) : (large ? 43 : 37); }

void ui_list_row(int y, int lines, struct ui_row r, bool on, bool rule, bool scroll)
{
    int step = ui_list_step(lines), right = UI_W - (scroll ? 7 : 0);
    uint32_t under = look->tones[on ? UI_SELECT : UI_BG];
    uint32_t ink = look->tones[on ? UI_ON_SELECT : r.dim ? UI_MUTED : UI_INK];
    uint32_t soft = look->tones[on ? UI_ON_SELECT : UI_MUTED];
    if (on && look->pill) {
        lv_obj_set_style_radius(fill(4, y + 1, right - 8, step - 2, under), look->radius, 0);
        soft = 0xc4c4c4;
    } else if (on) fill(0, y, right, step, under);
    else if (look->rules && lines > 1 && rule)
        fill(UI_PAD, y + step - 1, right - 2*UI_PAD, 1, look->tones[UI_LINE]);
    int x = UI_PAD, edge = right - UI_PAD;
    if (r.icon != UI_ICON_NONE) {
        icon(x, y + (step - 24)/2, UI_M, r.icon, ink);
        x += 34;
    }
    if (r.mark != UI_NO_MARK && r.mark != UI_NOT_CHOSEN) {
        mark(edge, y + step/2, r.mark, ink, under);
        edge -= r.mark == UI_MORE ? 24 : r.mark == UI_CHOSEN || r.mark == UI_HERE ? 28 : 38;
    }
    int body = ui_height(UI_BODY), small = ui_height(UI_SMALL);
    int ty = lines > 1 && r.detail ? y + (step - body - small - 2)/2 : y + (step - body)/2;
    if (r.tag && *r.tag) {
        int w = ui_width(UI_SMALL, r.tag), limit = (edge - x) * 3/5;
        const lv_font_t *font = font_of(UI_SMALL);
        bool was = large;
        // Large text may be too much for both. Then the tag is small, and maybe the text.
        if (large && edge - x - w - 8 < ui_width(r.strong || on ? UI_BOLD : UI_BODY, r.text)) {
            large = false;
            font = font_of(UI_SMALL);
            w = ui_width(UI_SMALL, r.tag);
        }
        large = was;
        int spare = edge - x - 8 - ui_width(r.strong || on ? UI_BOLD : UI_BODY, r.text); // Beside a short text
        if (w > limit) w = w < spare ? w : spare > limit ? spare : limit;
        label(edge - w, ty + (body - font->line_height)/2 + 1, w + 1, font->line_height, UI_RIGHT, font, soft, r.tag,
              LV_LABEL_LONG_MODE_DOTS);
        edge -= w + 8;
    }
    if (r.max > 0) {
        bar(edge - 72, y + step/2 - 6, 72, 12, r.level, r.max, ink);
        edge -= 80;
    }
    label(x, ty, edge - x, body, UI_LEFT, font_of(r.strong || on ? UI_BOLD : UI_BODY), ink, r.text,
          LV_LABEL_LONG_MODE_DOTS);
    int end = r.mark ? edge : right - UI_PAD;
    if (lines > 1 && r.sign) {
        int size = look->icons[UI_S]->line_height;
        icon(end - size, ty + body + 2 + (small - size)/2, UI_S, r.sign, soft);
        end -= size + 6;
    }
    if (lines > 1 && r.detail)
        label(x, ty + body + 2, end - x, small, UI_LEFT, font_of(UI_SMALL), soft,
              r.detail, LV_LABEL_LONG_MODE_DOTS);
}

void ui_scroll(int top, int bottom, int first, int visible, int count)
{
    int h = bottom - top, size = h * visible / count;
    fill(UI_W - 4, top, 1, h, look->tones[UI_LINE]);
    fill(UI_W - 5, top + (h - size) * first / (count - visible), 3, size, look->tones[UI_ACCENT]);
}

int ui_list_top(int count) { return UI_BOTTOM - count * ui_list_step(1); }

void ui_list_draw_in(struct ui_list *l, int lines, int top, int bottom,
                     void (*row)(int i, struct ui_row *out, void *ctx), void *ctx)
{
    int step = ui_list_step(lines), visible = (bottom - top) / step;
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
    for (int i = l->first; i < l->count && i < l->first + visible; ++i) {
        struct ui_row r = { .icon = UI_ICON_NONE };
        row(i, &r, ctx);
        ui_list_row(top + (i - l->first) * step, lines, r, i == l->selected, i + 1 < l->count && i + 1 != l->selected, scroll);
    }
    if (scroll) ui_scroll(top, bottom, l->first, visible, l->count);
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
// The letters of the owner's language come right after the plain ones, before the
// digit, which is quicker to hold. Then those of other languages.
static const char *group(enum handset_key key)
{
    static char out[64];
    const char *all = groups[key - HS_DIGIT_0], *own = T("abc|own letters");
    if (key < HS_DIGIT_2) return all;
    size_t n = strcspn(all, "0123456789");
    snprintf(out, sizeof out, "%.*s", (int)n, all);
    for (const char *c = own; *c; c += letter_size(c)) {
        if ((unsigned char)*c < 0x80 || phone_letter_key(phone_letter(c)) != '0' + (int)(key - HS_DIGIT_0)) continue;
        strncat(out, c, (size_t)letter_size(c));
    }
    for (const char *c = all + n; *c; c += letter_size(c)) {
        char one[5] = {0};
        memcpy(one, c, (size_t)letter_size(c));
        if (!strstr(out, one)) strcat(out, one);
    }
    return out;
}

static const char *const symbols[] = {
    ".", ",", "?", "!", "'", "\"", "-", "_", "@", "#", "/", ":", ";", "(", ")", "&",
    "+", "=", "*", "%", "$", "\u00a3", "\u20ac", "~", "<", ">", "[", "]", "{", "}", "\\", "|",
    "^", "`", "\u00b0", "\u2022"
};
// What people send most, then hands, hearts, and things to eat, do and see.
static const char faces[] =
    "😂🤣😊😍🥰😘😅😉😎" "😭😢🥺😔😩😡😱🙄🤔" "😀😃😄😁😆🙂🙃😇🤗" "😋😜🤪😏😒😬😴🤒🤢"
    "🤯🥳😳🤭🤫🫡🫠🤷🤦" "👍👎👌✌🤞👏🙌🙏💪" "👋🤝👀❤💔💕💙💚🖤" "🔥✨🎉🎂🎁💯✅❌❓"
    "☀🌧❄🌈🌙⭐🌹🌳🐶" "🐱🐦🐟🦋🍎🍕🍔🍟🍰" "☕🍺🍷⚽🏀🎮🎵🎬📷" "🏠🚗🚌🚆✈🚲⏰📞💰";
enum { SYMBOL_COLS = 9, FACE_ROWS = 6, FACES_KEPT = SYMBOL_COLS };
// The first row are those that the owner sent last.
static char recent_faces[FACES_KEPT][8];
static int face_count;

static const char *face(int i, char out[8])
{
    if (!face_count) {
        store_load("faces", recent_faces, sizeof recent_faces);
        for (const char *c = faces; *c; c += letter_size(c)) ++face_count;
    }
    *out = 0;
    if (*recent_faces[0]) {
        if (i < FACES_KEPT) return strcpy(out, recent_faces[i]);
        i -= FACES_KEPT;
    }
    const char *c = faces;
    while (i-- && *c) c += letter_size(c);
    memcpy(out, c, (size_t)letter_size(c));
    out[letter_size(c)] = 0;
    return out;
}

static int faces_shown(void) { char one[8]; face(0, one); return face_count + (*recent_faces[0] ? FACES_KEPT : 0); }

static void used_face(const char *text)
{
    int i = 0;
    while (i < FACES_KEPT - 1 && *recent_faces[i] && strcmp(recent_faces[i], text)) ++i;
    memmove(recent_faces + 1, recent_faces, (size_t)i * sizeof *recent_faces);
    snprintf(recent_faces[0], sizeof *recent_faces, "%s", text);
    // The row is always full, with the most common ones at its end.
    for (i = 1; i < FACES_KEPT; ++i) {
        const char *c = faces;
        for (bool there = *recent_faces[i]; !there; c += letter_size(c)) {
            char one[8] = {0};
            memcpy(one, c, (size_t)letter_size(c));
            there = true;
            for (int k = 0; k < i; ++k) there &= strcmp(recent_faces[k], one) != 0;
            if (there) strcpy(recent_faces[i], one);
        }
    }
    store_save("faces", recent_faces, sizeof recent_faces);
}

// The pending letter in the current case, as a string.
static void candidate(const struct ui_editor *e, char out[5])
{
    const char *at = group(e->pending);
    for (int i = 0; i < e->choice; ++i) at += letter_size(at);
    int n = letter_size(at);
    memcpy(out, at, n);
    out[n] = 0;
    if (e->mode != UI_UPPER && e->mode != UI_ABC_ONCE) return;
    capital(out);
}

static bool insert(struct ui_editor *e, const char *text)
{
    int n = (int)strlen(text), length = (int)strlen(e->text);
    if (length + n >= e->size) {
        e->error = N_("No more room");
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

// --- One press for each letter ---

enum { SPELL = -1 }; // The last offer: spell the word by tapping

static int letters(const char *word)
{
    int n = 0;
    for (; *word; word += letter_size(word)) ++n;
    return n;
}

// The word that is offered as number i. If none has just this length, number 0 is
// the start of a longer one, and of an unknown word a guess.
static bool offer(const char *keys, int i, char out[WORD_SIZE])
{
    int n = (int)strlen(keys);
    bool known = words_match(keys, 0, out, WORD_SIZE), whole = known && letters(out) == n;
    if (i || whole) return words_match(keys, whole ? i : i - 1, out, WORD_SIZE);
    char some[24];
    strcpy(some, keys);
    int have = n;
    while (!known && --have > 0) {
        some[have] = 0;
        known = words_match(some, 0, out, WORD_SIZE);
    }
    int at = 0;
    for (int k = 0; k < have; ++k) at += letter_size(out + at);
    for (int k = have; k < n; ++k) out[at++] = keys[k] == '1' ? '\'' : *groups[keys[k] - '0'];
    out[at] = 0;
    return true;
}

// Whether the words know this one, so that it can be learned.
static bool real(const struct ui_editor *e, const char *word) { return e->offer > 0 || (e->offer == 0 && words_match(e->keys, 0, (char[WORD_SIZE]){0}, WORD_SIZE) && letters(word) == (int)strlen(e->keys)); }

static void word_in_hand(const struct ui_editor *e, char out[WORD_SIZE])
{
    *out = 0;
    if (!*e->keys || e->offer == SPELL) return;
    offer(e->keys, e->offer, out);
    int n = (int)strlen(e->keys), i = 0;
    bool all = n > 1 && e->capitals == (1U << n) - 1;
    for (char *c = out; *c; c += letter_size(c), ++i)
        if (all || e->capitals >> i & 1) capital(c);
}

static void drop_word(struct ui_editor *e)
{
    *e->keys = 0;
    e->offer = 0;
    e->capitals = 0;
}

static void accept(struct ui_editor *e)
{
    char word[WORD_SIZE], plain[WORD_SIZE];
    word_in_hand(e, word);
    if (!*word) return drop_word(e);
    offer(e->keys, e->offer, plain);
    bool learn = real(e, plain);
    enum ui_mode mode = e->mode;
    if (insert(e, word) && learn) words_learn(plain);
    e->mode = mode; // The case was settled with each key
    drop_word(e);
}

static void add_key(struct ui_editor *e, char key)
{
    size_t n = strlen(e->keys);
    if (n >= WORD_KEYS) return;
    if (e->mode != UI_LOWER) e->capitals |= 1U << n;
    if (e->mode == UI_ABC_ONCE) e->mode = UI_LOWER;
    e->keys[n] = key;
    e->keys[n+1] = 0;
    e->offer = 0;
}

static void take_key(struct ui_editor *e)
{
    size_t n = strlen(e->keys);
    bool big = e->capitals >> (n - 1) & 1;
    e->keys[n-1] = 0;
    e->capitals &= ~(1U << (n - 1));
    e->offer = 0;
    if (n == 1 && big && e->mode == UI_LOWER) e->mode = UI_ABC_ONCE;
}

// A full stop right behind a word becomes an apostrophe if a letter follows
// and that makes a word: "it." and then 7 is "it's".
static bool apostrophe(struct ui_editor *e, char key)
{
    char keys[24], word[WORD_SIZE];
    int n = (int)strlen(e->before), from = e->cursor - (e->pending ? 0 : 1);
    bool stop = e->pending ? e->pending == HS_DIGIT_1 && !e->choice : from > 0 && e->text[from] == '.';
    if (!n || !stop || n + 2 > WORD_KEYS) return false;
    snprintf(keys, sizeof keys, "%.21s1%c", e->before, key);
    if (!words_match(keys, 0, word, sizeof word) || letters(word) != n + 2) return false;
    unsigned capitals = 0;
    for (int i = n; i--;) {
        do --from; while (from > 0 && ((unsigned char)e->text[from] & 0xc0) == 0x80);
        char c = e->text[from];
        if (c >= 'A' && c <= 'Z') capitals |= 1U << i;
    }
    if (from < 0) return false;
    memmove(e->text + from, e->text + e->cursor, strlen(e->text + e->cursor) + 1);
    e->cursor = from;
    e->pending = HS_NONE;
    strcpy(e->keys, keys);
    e->capitals = capitals;
    if (e->mode == UI_UPPER) e->capitals |= 3U << n;
    e->offer = 0;
    return true;
}

static void next_offer(struct ui_editor *e, int way)
{
    char word[WORD_SIZE];
    if (way > 0 && e->offer != SPELL) e->offer = offer(e->keys, e->offer + 1, word) ? e->offer + 1 : SPELL;
    else if (way > 0) e->offer = 0;
    else if (e->offer != SPELL) --e->offer; // The one before the first is SPELL
    else while (offer(e->keys, e->offer + 1, word)) ++e->offer;
}

// The owner spelled a word, and another key than a letter ends it.
static void end_spelling(struct ui_editor *e)
{
    char word[WORD_SIZE];
    int n = e->cursor - e->start;
    if (e->spell && n > 0 && n < WORD_SIZE) {
        memcpy(word, e->text + e->start, (size_t)n);
        word[n] = 0;
        if (e->once && *word >= 'A' && *word <= 'Z') *word += 'a' - 'A';
        words_learn(word);
    }
    e->spell = false;
}

// False if the key also does what it does without prediction.
static bool word_key(struct ui_editor *e, enum handset_key key)
{
    bool letter = key >= HS_DIGIT_2 && key <= HS_DIGIT_9, held = key >= HS_HOLD_2 && key <= HS_HOLD_9;
    if (e->spell) {
        bool goes_on = letter || held || key == HS_HASH || (key == HS_RIGHT && e->pending) ||
                       ((key == HS_BACK || key == HS_RIGHT_SOFT) && e->cursor + !!e->pending > e->start);
        if (goes_on) return false;
        commit(e);
        end_spelling(e);
        return key == HS_RIGHT;
    }
    if (letter && e->offer == SPELL) {
        e->once = e->capitals & 1 && !(e->capitals & 2);
        if (e->once) e->mode = UI_ABC_ONCE;
        drop_word(e);
        e->spell = true;
        e->start = e->cursor;
        return false;
    }
    if (letter) {
        char digit = (char)('0' + key - HS_DIGIT_0);
        if (*e->keys || !apostrophe(e, digit)) {
            commit(e);
            add_key(e, digit);
        }
        *e->before = 0;
        return true;
    }
    *e->before = 0;
    if (!*e->keys) return false;
    if (held) {
        // The press added it to the word.
        take_key(e);
        accept(e);
        return false;
    }
    switch (key) {
    case HS_UP: next_offer(e, -1); return true;
    case HS_DOWN: next_offer(e, 1); return true;
    case HS_BACK: case HS_RIGHT_SOFT: take_key(e); return true;
    case HS_HASH: return false; // For the letters that follow
    case HS_LEFT_SOFT: return false;
    case HS_DIGIT_1: {
        char keys[24];
        strcpy(keys, e->keys);
        accept(e);
        strcpy(e->before, keys);
        return false;
    }
    default:
        accept(e);
        return key == HS_RIGHT;
    }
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
        int count = e->faces ? faces_shown() : COUNT(symbols), step = key == HS_UP ? -SYMBOL_COLS : key == HS_DOWN ? SYMBOL_COLS :
                    key == HS_LEFT ? -1 : key == HS_RIGHT ? 1 : 0;
        if (step) e->symbol = (e->symbol + step + count) % count;
        else if (key == HS_OK && e->faces) {
            char one[8];
            if (insert(e, face(e->symbol, one))) used_face(one);
            e->symbol = -1;
        } else if (key == HS_OK) { insert(e, symbols[e->symbol]); e->symbol = -1; }
        else if (key == HS_STAR && e->faces) {
            e->faces = false;
            e->symbol = 0;
        }
        else if (key == HS_LEFT_SOFT || key == HS_BACK || key == HS_STAR || key == HS_RIGHT_SOFT) e->symbol = -1;
        else return UI_EDIT_IGNORED;
        return UI_EDIT_CHANGED;
    }
    if (e->predict && word_key(e, key)) return UI_EDIT_CHANGED;
    if (e->pending && key == e->pending && now < e->due) {
        const char *at = group(key);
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
    else if (key == HS_STAR) {
        e->faces = e->emoji;
        e->symbol = 0;
    }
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
    // At the end of all time the caller wants everything that is in hand.
    bool word = now == INT64_MAX && (*e->keys || e->spell);
    if (*e->keys && word) accept(e);
    if (!e->pending || now < e->due) return word;
    settle(e);
    if (word) end_spelling(e);
    return true;
}

bool ui_editor_holds(const struct ui_editor *e) { return !e->digits && e->symbol < 0; }

void ui_editor_draw(const struct ui_editor *e, int y, int h)
{
    enum { LONGEST = WORD_SIZE + 8 }; // What is in hand
    static char shown[1024];
    char pending[WORD_SIZE] = {0};
    bool word = *e->keys;
    if (word) word_in_hand(e, pending);
    else if (e->pending) candidate(e, pending);
    if (*pending == '\n') strcpy(pending, "\u2193");
    int at, n = 0;
    if (e->secret) {
        for (const char *c = e->text; *c && n < (int)sizeof shown - LONGEST; c += letter_size(c)) shown[n++] = '*';
        at = 0;
        for (int i = 0; i < e->cursor; i += letter_size(e->text + i)) ++at;
        shown[n] = 0;
    } else {
        n = snprintf(shown, sizeof shown - LONGEST, "%s", e->text);
        if (n > (int)sizeof shown - LONGEST - 1) n = (int)sizeof shown - LONGEST - 1;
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
    lv_label_get_letter_pos(text, letter + (uint32_t)letters(pending), &to);
    int room = h - 12, top = e->multiline ? 6 : (h - row)/2, left = 7;
    if (e->multiline && from.y + row > room) top -= from.y + row - room;
    int end = word ? to.x : from.x;
    if (!e->multiline && end > inner - 14) left -= end - inner + 14;
    lv_obj_set_pos(text, left, top);
    lv_obj_t *cursor = lv_obj_create(field);
    lv_obj_remove_style_all(cursor);
    lv_obj_set_style_bg_opa(cursor, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(cursor, lv_color_hex(look->tones[UI_ACCENT]), 0);
    if (word) {
        // A line under the word in hand, in red if nobody knows it.
        bool known = words_match(e->keys, 0, pending, sizeof pending);
        int w = to.y == from.y ? to.x - from.x : inner - from.x;
        lv_obj_t *line = lv_obj_create(field);
        lv_obj_remove_style_all(line);
        lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(line, lv_color_hex(look->tones[known ? UI_ACCENT : UI_ALERT]), 0);
        lv_obj_set_pos(line, left + from.x, top + from.y + row - 1);
        lv_obj_set_size(line, w, 2);
        lv_obj_set_pos(cursor, left + to.x + 1, top + to.y + 1);
        lv_obj_set_size(cursor, 2, row - 2);
    } else if (extra) {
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
    int count = e->faces ? faces_shown() : COUNT(symbols), rows = (count + SYMBOL_COLS - 1) / SYMBOL_COLS, first = 0, size = 26;
    if (rows > FACE_ROWS) {
        first = e->symbol / SYMBOL_COLS - FACE_ROWS/2;
        if (first > rows - FACE_ROWS) first = rows - FACE_ROWS;
        if (first < 0) first = 0;
        rows = FACE_ROWS;
    }
    int gy = UI_BOTTOM - rows*size - 6;
    fill(0, gy - 6, UI_W, UI_BOTTOM - gy + 6, look->tones[UI_BG]);
    for (int i = first * SYMBOL_COLS; i < count && i < (first + rows) * SYMBOL_COLS; ++i) {
        int sx = 3 + i % SYMBOL_COLS * size, sy = gy + (i / SYMBOL_COLS - first) * size;
        bool on = i == e->symbol;
        char one[8];
        if (on) lv_obj_set_style_radius(fill(sx, sy, size, size, look->tones[UI_SELECT]), look->radius/2, 0);
        ui_text(sx, sy + (size - row)/2, size, UI_CENTRE, UI_BODY, on ? UI_ON_SELECT : UI_INK, e->faces ? face(i, one) : symbols[i]);
    }
}

// What the keys can mean. The last one is to spell the word, one Up away. It is
// always in sight if the word is a guess.
static void draw_offers(const struct ui_editor *e, int y)
{
    enum { PAD = 5 };
    char word[WORD_SIZE];
    struct ui_editor one = *e;
    int count = 0, from = 0, room = UI_W - 2*UI_PAD + 2*PAD, h = ui_height(UI_SMALL);
    while (offer(e->keys, count, word)) ++count;
    bool guess = !words_match(e->keys, 0, word, sizeof word) || letters(word) != (int)strlen(e->keys);
    const char *spell = T("Spell it");
    int last = ui_width(UI_SMALL, spell) + 2*PAD;
    if (guess) room -= last;
    int chosen = e->offer == SPELL ? count : e->offer;
    for (int x = UI_PAD - PAD, i = 0; i <= count; ++i) {
        one.offer = i;
        word_in_hand(&one, word);
        const char *text = i < count ? word : spell;
        int w = ui_width(UI_SMALL, text) + 2*PAD;
        if (guess && i == count) x = UI_PAD - PAD + room;
        // Start again further on until the chosen one fits.
        else if (x + w > UI_PAD - PAD + room) {
            if (guess && (chosen == count || i > chosen)) { i = count - 1; continue; }
            if (i > chosen || i == from) return;
            fill(0, y - 2, UI_W, h + 4, look->tones[UI_BG]);
            from = i--;
            x = UI_PAD - PAD;
            continue;
        }
        if (i == chosen) lv_obj_set_style_radius(fill(x, y - 2, w, h + 4, look->tones[UI_SELECT]), look->radius/2, 0);
        ui_text(x, y, w, UI_CENTRE, UI_SMALL, i == chosen ? UI_ON_SELECT : i < count ? UI_INK : UI_MUTED, text);
        x += w;
    }
}

void ui_editor_hint(const struct ui_editor *e, int y)
{
    static const char *const modes[] = { "Abc", "abc", "ABC" };
    if (e->symbol >= 0) return;
    if (e->error) ui_text(UI_PAD, y, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, UI_ALERT, T(e->error));
    else if (*e->keys) draw_offers(e, y);
    else if (!e->digits) ui_text(UI_PAD, y, 80, UI_LEFT, UI_SMALL, UI_MUTED, modes[e->mode]);
}
