#include "ui.h"

const struct palette palettes[] = {
    {"Matrix", 0x000000, 0xbcffba, 0x31ff48, 0xff3a32},
    {"One Bit", 0xefece2, 0x000000, 0x000000, 0x000000},
    {"Minimal", 0x101010, 0xf4f4f4, 0xe0e0e0, 0xffffff}
};
const struct palette *colors = palettes;
bool minimal, one_bit, splash;
struct ui_softkeys softkeys;

void ui_theme(int index)
{
    colors = &palettes[index];
    one_bit = index == 1;
    minimal = index == 2;
}

void ui_keys(const char *left, const char *centre, const char *right)
{
    softkeys = (struct ui_softkeys){ left, centre, right };
}

lv_obj_t *label(int x, int y, int width, lv_text_align_t align,
                       const char *str, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *obj = lv_label_create(lv_screen_active());
    if (!splash && minimal) font = font == &vt323_64 ? &lv_font_montserrat_40 : &lv_font_montserrat_14;
    if (!splash && !minimal)
        font = font == &vt323_64 ? (one_bit ? &ink_40 : &ink_60) : &ink_16;
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_width(obj, width);
    lv_obj_set_style_text_align(obj, align, 0);
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    lv_label_set_text(obj, str);
    return obj;
}

void center(int y, const char *text, const lv_font_t *font, uint32_t ink)
{
    label(0, y, WIDTH, LV_TEXT_ALIGN_CENTER, text, font, ink);
}

void row(int i, const char *text, bool selected)
{
    lv_obj_t *obj = label(5, 65 + i * 27, WIDTH - 10, LV_TEXT_ALIGN_LEFT, text,
                          &vt323_22, minimal ? (selected ? colors->ink : 0xababab) :
                          (selected ? colors->bg : colors->ink));
    lv_obj_set_style_pad_left(obj, 6, 0);
    if (!one_bit && !minimal) {
        lv_obj_set_style_pad_top(obj, 4, 0);
        lv_obj_set_style_pad_bottom(obj, 4, 0);
    }
    if (selected) {
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(obj, lv_color_hex(minimal ? 0x242424 : colors->accent), 0);
        if (minimal) {
            lv_obj_set_style_border_side(obj, LV_BORDER_SIDE_LEFT, 0);
            lv_obj_set_style_border_width(obj, 3, 0);
            lv_obj_set_style_border_color(obj, lv_color_hex(colors->ink), 0);
        }
    }
}
