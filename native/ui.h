// Drawing for native screens, in the current theme.
#pragma once

#include <lvgl.h>
#include <stdbool.h>
#include <stdint.h>

LV_FONT_DECLARE(vt323_18)
LV_FONT_DECLARE(vt323_22)
LV_FONT_DECLARE(vt323_64)
LV_FONT_DECLARE(ink_16)
LV_FONT_DECLARE(ink_40)
LV_FONT_DECLARE(ink_60)

enum { WIDTH = 240, MAIN_H = 320, COVER_H = 240 };
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

struct palette { const char *name; uint32_t bg, ink, accent, alert; };
extern const struct palette palettes[3];
extern const struct palette *colors;
extern bool minimal, one_bit, splash;
void ui_theme(int index);

lv_obj_t *label(int x, int y, int width, lv_text_align_t align,
                const char *str, const lv_font_t *font, uint32_t color);
void center(int y, const char *text, const lv_font_t *font, uint32_t ink);
void row(int i, const char *text, bool selected);

// Softkey labels for this frame. Centre names what OK does and may be NULL.
struct ui_softkeys { const char *left, *centre, *right; };
extern struct ui_softkeys softkeys;
void ui_keys(const char *left, const char *centre, const char *right);
