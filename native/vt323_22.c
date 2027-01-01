/*******************************************************************************
 * Size: 22 px
 * Bpp: 1
 * Opts: --font simulator/fonts/VT323-Regular.ttf --size 22 --bpp 1 -r 0x20-0x7e --format lvgl --no-compress --no-prefilter -o native/vt323_22.c
 ******************************************************************************/

#ifdef LV_LVGL_H_INCLUDE_SIMPLE
#include "lvgl.h"
#else
#include "lvgl/lvgl.h"
#endif

#ifndef VT323_22
#define VT323_22 1
#endif

#if VT323_22

/*-----------------
 *    BITMAPS
 *----------------*/

/*Store the image of the glyphs*/
static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {
    /* U+0020 " " */
    0x0,

    /* U+0021 "!" */
    0xff, 0xff, 0xc3, 0xc0,

    /* U+0022 "\"" */
    0xde, 0xf6,

    /* U+0023 "#" */
    0x6c, 0xdb, 0xff, 0xf6, 0xcd, 0x9b, 0x7f, 0xfe,
    0xd9, 0xb0,

    /* U+0024 "$" */
    0x18, 0x31, 0xf3, 0xed, 0xfb, 0xf6, 0x2c, 0x7c,
    0xf8, 0x7e, 0xfd, 0xef, 0x9f, 0xc, 0x18,

    /* U+0025 "%" */
    0x62, 0xc7, 0xd7, 0xa6, 0xcd, 0x86, 0xc, 0x34,
    0xdd, 0xbe, 0x2c, 0x40,

    /* U+0026 "&" */
    0x38, 0x71, 0xb3, 0x63, 0x26, 0x5e, 0xa6, 0xcd,
    0xbf, 0x7b, 0xb7, 0x60,

    /* U+0027 "'" */
    0xfc,

    /* U+0028 "(" */
    0x36, 0x6c, 0xcc, 0xcc, 0xcc, 0xcc, 0x66, 0x33,

    /* U+0029 ")" */
    0xc6, 0x62, 0x23, 0x33, 0x33, 0x22, 0x66, 0xcc,

    /* U+002A "*" */
    0x30, 0xcf, 0xff, 0x38, 0xef, 0xff, 0x30,

    /* U+002B "+" */
    0x30, 0xc3, 0xc, 0xff, 0xf3, 0xc, 0x30,

    /* U+002C "," */
    0xff, 0xb7, 0xb0,

    /* U+002D "-" */
    0xff,

    /* U+002E "." */
    0xfc,

    /* U+002F "/" */
    0x6, 0xc, 0x18, 0x60, 0x83, 0x6, 0xc, 0x10,
    0x60, 0x83, 0x6, 0xc, 0x30, 0x60,

    /* U+0030 "0" */
    0x30, 0xcc, 0xf3, 0xcf, 0x3c, 0xf3, 0xcf, 0x3c,
    0xcc, 0x30,

    /* U+0031 "1" */
    0x30, 0xc7, 0x1c, 0x30, 0xc3, 0xc, 0x30, 0xc3,
    0x3f, 0x7c,

    /* U+0032 "2" */
    0x79, 0xec, 0xf3, 0xc, 0x21, 0x86, 0x31, 0x86,
    0x3f, 0xfc,

    /* U+0033 "3" */
    0x79, 0xec, 0xf3, 0xc, 0x23, 0x8e, 0xf, 0x3c,
    0xde, 0x78,

    /* U+0034 "4" */
    0xe, 0xe, 0x16, 0x16, 0x66, 0x66, 0x66, 0x66,
    0xfe, 0x7e, 0x6, 0x6, 0x6,

    /* U+0035 "5" */
    0xfd, 0xfb, 0x6, 0xd, 0x9b, 0x3b, 0x76, 0x7,
    0x9b, 0x33, 0xc7, 0x80,

    /* U+0036 "6" */
    0x38, 0x71, 0x83, 0xc, 0x18, 0x3e, 0x7c, 0xe6,
    0xcd, 0x99, 0xc3, 0x80,

    /* U+0037 "7" */
    0xff, 0xf0, 0xc3, 0xc, 0x31, 0x84, 0x30, 0xc3,
    0x18, 0x60,

    /* U+0038 "8" */
    0x79, 0xec, 0xf3, 0xcd, 0x27, 0x9e, 0xcf, 0x3c,
    0xde, 0x78,

    /* U+0039 "9" */
    0x70, 0xe3, 0x36, 0x6c, 0xf8, 0xfd, 0xfb, 0x6,
    0x18, 0x37, 0x8f, 0x0,

    /* U+003A ":" */
    0xfc, 0x0, 0xfc,

    /* U+003B ";" */
    0xff, 0x80, 0x7, 0xfd, 0xbd, 0x80,

    /* U+003C "<" */
    0x18, 0xcc, 0x66, 0x33, 0x18, 0x61, 0x8c, 0x31,
    0x80,

    /* U+003D "=" */
    0xfb, 0xe0, 0x0, 0xfb, 0xe0,

    /* U+003E ">" */
    0xc6, 0x18, 0xc3, 0x18, 0x63, 0x33, 0x19, 0x8c,
    0x0,

    /* U+003F "?" */
    0x78, 0xf3, 0x1e, 0x30, 0x61, 0x6, 0xc, 0x18,
    0x30, 0x0, 0xc1, 0x80,

    /* U+0040 "@" */
    0x3c, 0xc9, 0x96, 0xfd, 0xfb, 0x76, 0xed, 0xdb,
    0xbd, 0x83, 0x3, 0xc7, 0x80,

    /* U+0041 "A" */
    0x38, 0x78, 0xf1, 0x66, 0xcd, 0x99, 0xb3, 0x7e,
    0xff, 0x1e, 0x3c, 0x60,

    /* U+0042 "B" */
    0xfd, 0xfb, 0x1e, 0x3c, 0x78, 0xbf, 0x7e, 0xc7,
    0x8f, 0x1f, 0xef, 0xc0,

    /* U+0043 "C" */
    0x3c, 0x79, 0x9b, 0x3c, 0x18, 0x30, 0x60, 0xc0,
    0xcd, 0x99, 0xe3, 0xc0,

    /* U+0044 "D" */
    0xf9, 0xf3, 0x36, 0x6c, 0x78, 0xf1, 0xe3, 0xc7,
    0x9b, 0x37, 0xcf, 0x80,

    /* U+0045 "E" */
    0xfb, 0xec, 0x30, 0xc3, 0xf, 0xbe, 0xc3, 0xc,
    0x3e, 0xf8,

    /* U+0046 "F" */
    0xfb, 0xec, 0x30, 0xc3, 0xf, 0xbe, 0xc3, 0xc,
    0x30, 0xc0,

    /* U+0047 "G" */
    0x3c, 0x3c, 0x63, 0x63, 0xc0, 0xc0, 0xcf, 0xcf,
    0xc3, 0x63, 0x63, 0x3c, 0x3c,

    /* U+0048 "H" */
    0xc7, 0x8f, 0x1e, 0x3c, 0x78, 0xff, 0xff, 0xc7,
    0x8f, 0x1e, 0x3c, 0x60,

    /* U+0049 "I" */
    0xff, 0x66, 0x66, 0x66, 0x66, 0x6f, 0xf0,

    /* U+004A "J" */
    0x3c, 0xf1, 0x86, 0x18, 0x61, 0x86, 0x1b, 0x6d,
    0x9e, 0x78,

    /* U+004B "K" */
    0xc7, 0x8f, 0x1e, 0x3d, 0x9b, 0x3c, 0x78, 0xd9,
    0x8f, 0x1e, 0x3c, 0x60,

    /* U+004C "L" */
    0xc1, 0x83, 0x6, 0xc, 0x18, 0x30, 0x60, 0xc1,
    0x83, 0x7, 0xef, 0xc0,

    /* U+004D "M" */
    0xc7, 0x8f, 0xbf, 0x7e, 0xfd, 0xff, 0xff, 0xdf,
    0xbf, 0x7e, 0x3c, 0x60,

    /* U+004E "N" */
    0xc7, 0x8f, 0x9f, 0x3f, 0x7a, 0xf7, 0xef, 0xdf,
    0x9f, 0x3e, 0x3c, 0x60,

    /* U+004F "O" */
    0x3c, 0x79, 0x9b, 0x3c, 0x78, 0xf1, 0xe3, 0xc6,
    0xcd, 0x99, 0xe3, 0xc0,

    /* U+0050 "P" */
    0xfd, 0xfb, 0x1e, 0x3c, 0x78, 0xbf, 0x7e, 0xc1,
    0x83, 0x6, 0xc, 0x0,

    /* U+0051 "Q" */
    0x3c, 0x78, 0xb3, 0x6c, 0x78, 0xf1, 0xe3, 0xc6,
    0xd9, 0xb1, 0xe3, 0xc1, 0x83, 0x3, 0x6,

    /* U+0052 "R" */
    0xfd, 0xfb, 0x3e, 0x7c, 0xd9, 0xbe, 0x7c, 0xcd,
    0x9b, 0x36, 0x3c, 0x60,

    /* U+0053 "S" */
    0x7c, 0xfb, 0x1e, 0x3c, 0x8, 0x1f, 0x3e, 0x7,
    0x8f, 0x1b, 0xe7, 0xc0,

    /* U+0054 "T" */
    0xfe, 0x7e, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18,
    0x18, 0x18, 0x18, 0x18, 0x18,

    /* U+0055 "U" */
    0xc7, 0x8f, 0x1e, 0x3c, 0x78, 0xf1, 0xe3, 0xc7,
    0x8f, 0x1b, 0xe7, 0xc0,

    /* U+0056 "V" */
    0xc7, 0x8f, 0x1e, 0x3c, 0x6c, 0xd9, 0xb3, 0x6c,
    0xd8, 0xf0, 0xc1, 0x80,

    /* U+0057 "W" */
    0xdf, 0xbf, 0x7e, 0xfd, 0xfb, 0xf7, 0xee, 0xdd,
    0xdb, 0xb3, 0x26, 0x40,

    /* U+0058 "X" */
    0xc7, 0x8d, 0x9b, 0x36, 0xc5, 0xe, 0x1c, 0x6c,
    0xcd, 0x9e, 0x3c, 0x60,

    /* U+0059 "Y" */
    0xc7, 0x8f, 0x1a, 0x26, 0xcd, 0x8f, 0xc, 0x18,
    0x30, 0x60, 0xc1, 0x80,

    /* U+005A "Z" */
    0xff, 0xf0, 0xc3, 0xc, 0x33, 0xc, 0x63, 0xc,
    0x3f, 0xfc,

    /* U+005B "[" */
    0xff, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xff,

    /* U+005C "\\" */
    0xc0, 0xc1, 0x83, 0x2, 0x6, 0x4, 0xc, 0x18,
    0x30, 0x20, 0x60, 0x60, 0xc1, 0x83,

    /* U+005D "]" */
    0xfd, 0xb6, 0xdb, 0x6d, 0xb6, 0xff,

    /* U+005E "^" */
    0x18, 0x30, 0xf3, 0x66, 0xd8, 0xf1, 0x80,

    /* U+005F "_" */
    0xff, 0xfc,

    /* U+0060 "`" */
    0xd9, 0xb0,

    /* U+0061 "a" */
    0x78, 0xf0, 0x30, 0x67, 0xd9, 0xb3, 0x3f, 0x7e,

    /* U+0062 "b" */
    0xc1, 0x83, 0x6, 0xd, 0xdb, 0xbb, 0x76, 0xc7,
    0x9b, 0x35, 0xcb, 0x80,

    /* U+0063 "c" */
    0x3c, 0x79, 0x9b, 0x3c, 0xc, 0xd9, 0x9e, 0x3c,

    /* U+0064 "d" */
    0x6, 0xc, 0x18, 0x33, 0x66, 0xf1, 0xe3, 0xc7,
    0x8f, 0x19, 0xb3, 0x60,

    /* U+0065 "e" */
    0x3c, 0x3c, 0x63, 0x63, 0xff, 0x7f, 0x60, 0x3c,
    0x3c,

    /* U+0066 "f" */
    0x3c, 0xf6, 0x18, 0xff, 0xf6, 0x18, 0x61, 0x86,
    0x3c, 0xf0,

    /* U+0067 "g" */
    0x3e, 0x7d, 0x9b, 0x3c, 0x78, 0xdb, 0x9f, 0x3e,
    0x18, 0x31, 0xe3, 0xc0,

    /* U+0068 "h" */
    0xc1, 0x83, 0x6, 0xf, 0xdf, 0xb1, 0xe3, 0xc7,
    0x8f, 0x1e, 0x3c, 0x60,

    /* U+0069 "i" */
    0x30, 0xc0, 0x0, 0x71, 0xc3, 0xc, 0x30, 0xc3,
    0x3f, 0x7c,

    /* U+006A "j" */
    0x18, 0xc0, 0x7, 0xbc, 0x63, 0x18, 0xc6, 0x31,
    0x98, 0xdc, 0xe0,

    /* U+006B "k" */
    0xc0, 0xc0, 0xc0, 0xc0, 0xce, 0xce, 0xd8, 0xd8,
    0xf0, 0xd8, 0xd8, 0xcf, 0xcf,

    /* U+006C "l" */
    0x71, 0xc3, 0xc, 0x30, 0xc3, 0xc, 0x30, 0xc3,
    0x3f, 0x7c,

    /* U+006D "m" */
    0xfd, 0xfb, 0x7e, 0xfd, 0xfb, 0xf7, 0xef, 0xde,

    /* U+006E "n" */
    0xfd, 0xfb, 0x1e, 0x3c, 0x78, 0xf1, 0xe3, 0xc6,

    /* U+006F "o" */
    0x3c, 0x79, 0x9b, 0x3c, 0x6c, 0xd9, 0x9e, 0x3c,

    /* U+0070 "p" */
    0xdd, 0xbb, 0xb7, 0x6c, 0x79, 0xb3, 0x7e, 0xfd,
    0x83, 0x6, 0xc, 0x0,

    /* U+0071 "q" */
    0x3e, 0x7d, 0x9b, 0x3c, 0x78, 0xdb, 0x9f, 0x3e,
    0xc, 0x18, 0x30, 0x60,

    /* U+0072 "r" */
    0xdf, 0xbd, 0x9b, 0x36, 0xc, 0x18, 0x78, 0xf0,

    /* U+0073 "s" */
    0x79, 0xec, 0x30, 0x78, 0x30, 0xfe, 0x78,

    /* U+0074 "t" */
    0x30, 0x60, 0xc1, 0x8f, 0xef, 0xcc, 0x18, 0x30,
    0x60, 0xc0, 0xf1, 0xe0,

    /* U+0075 "u" */
    0xc7, 0x8f, 0x1e, 0x3c, 0x78, 0xf1, 0xbf, 0x7e,

    /* U+0076 "v" */
    0xc7, 0x8d, 0x9b, 0x36, 0xcd, 0x8f, 0xc, 0x18,

    /* U+0077 "w" */
    0xdf, 0xbf, 0x7e, 0xed, 0xdd, 0xbb, 0x32, 0x64,

    /* U+0078 "x" */
    0xcf, 0x36, 0xdb, 0x39, 0xb6, 0xf3, 0xcc,

    /* U+0079 "y" */
    0xc7, 0x8d, 0x9b, 0x36, 0xcd, 0x9b, 0x14, 0x18,
    0x30, 0x63, 0x87, 0x0,

    /* U+007A "z" */
    0xfd, 0xf8, 0x60, 0xc3, 0x18, 0x30, 0x7e, 0xfc,

    /* U+007B "{" */
    0x1c, 0xc3, 0xc, 0x30, 0xc3, 0x38, 0xe0, 0xc3,
    0xc, 0x30, 0xc1, 0xc7,

    /* U+007C "|" */
    0xff, 0xff, 0xff, 0xff,

    /* U+007D "}" */
    0xe0, 0xc3, 0xc, 0x30, 0xc3, 0x7, 0x1c, 0xc3,
    0xc, 0x30, 0xce, 0x38,

    /* U+007E "~" */
    0x37, 0xef, 0xde, 0xbd, 0xfb, 0xf3, 0x0
};


/*---------------------
 *  GLYPH DESCRIPTION
 *--------------------*/

static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {
    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0} /* id = 0 reserved */,
    {.bitmap_index = 0, .adv_w = 141, .box_w = 1, .box_h = 1, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 1, .adv_w = 141, .box_w = 2, .box_h = 13, .ofs_x = 3, .ofs_y = 0},
    {.bitmap_index = 5, .adv_w = 141, .box_w = 5, .box_h = 3, .ofs_x = 2, .ofs_y = 11},
    {.bitmap_index = 7, .adv_w = 141, .box_w = 7, .box_h = 11, .ofs_x = 1, .ofs_y = 2},
    {.bitmap_index = 17, .adv_w = 141, .box_w = 7, .box_h = 17, .ofs_x = 1, .ofs_y = -2},
    {.bitmap_index = 32, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 44, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 56, .adv_w = 141, .box_w = 2, .box_h = 3, .ofs_x = 3, .ofs_y = 11},
    {.bitmap_index = 57, .adv_w = 141, .box_w = 4, .box_h = 16, .ofs_x = 3, .ofs_y = -2},
    {.bitmap_index = 65, .adv_w = 141, .box_w = 4, .box_h = 16, .ofs_x = 2, .ofs_y = -2},
    {.bitmap_index = 73, .adv_w = 141, .box_w = 6, .box_h = 9, .ofs_x = 1, .ofs_y = 2},
    {.bitmap_index = 80, .adv_w = 141, .box_w = 6, .box_h = 9, .ofs_x = 1, .ofs_y = 2},
    {.bitmap_index = 87, .adv_w = 141, .box_w = 3, .box_h = 7, .ofs_x = 3, .ofs_y = -4},
    {.bitmap_index = 90, .adv_w = 141, .box_w = 4, .box_h = 2, .ofs_x = 2, .ofs_y = 5},
    {.bitmap_index = 91, .adv_w = 141, .box_w = 2, .box_h = 3, .ofs_x = 3, .ofs_y = 0},
    {.bitmap_index = 92, .adv_w = 141, .box_w = 7, .box_h = 16, .ofs_x = 1, .ofs_y = -2},
    {.bitmap_index = 106, .adv_w = 141, .box_w = 6, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 116, .adv_w = 141, .box_w = 6, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 126, .adv_w = 141, .box_w = 6, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 136, .adv_w = 141, .box_w = 6, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 146, .adv_w = 141, .box_w = 8, .box_h = 13, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 159, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 171, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 183, .adv_w = 141, .box_w = 6, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 193, .adv_w = 141, .box_w = 6, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 203, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 215, .adv_w = 141, .box_w = 2, .box_h = 11, .ofs_x = 3, .ofs_y = 0},
    {.bitmap_index = 218, .adv_w = 141, .box_w = 3, .box_h = 14, .ofs_x = 3, .ofs_y = -4},
    {.bitmap_index = 224, .adv_w = 141, .box_w = 5, .box_h = 13, .ofs_x = 2, .ofs_y = 0},
    {.bitmap_index = 233, .adv_w = 141, .box_w = 6, .box_h = 6, .ofs_x = 2, .ofs_y = 3},
    {.bitmap_index = 238, .adv_w = 141, .box_w = 5, .box_h = 13, .ofs_x = 2, .ofs_y = 0},
    {.bitmap_index = 247, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 259, .adv_w = 141, .box_w = 7, .box_h = 14, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 272, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 284, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 296, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 308, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 320, .adv_w = 141, .box_w = 6, .box_h = 13, .ofs_x = 2, .ofs_y = 0},
    {.bitmap_index = 330, .adv_w = 141, .box_w = 6, .box_h = 13, .ofs_x = 2, .ofs_y = 0},
    {.bitmap_index = 340, .adv_w = 141, .box_w = 8, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 353, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 365, .adv_w = 141, .box_w = 4, .box_h = 13, .ofs_x = 2, .ofs_y = 0},
    {.bitmap_index = 372, .adv_w = 141, .box_w = 6, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 382, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 394, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 2, .ofs_y = 0},
    {.bitmap_index = 406, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 418, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 430, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 442, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 454, .adv_w = 141, .box_w = 7, .box_h = 17, .ofs_x = 1, .ofs_y = -4},
    {.bitmap_index = 469, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 481, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 493, .adv_w = 141, .box_w = 8, .box_h = 13, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 506, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 518, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 530, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 542, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 554, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 566, .adv_w = 141, .box_w = 6, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 576, .adv_w = 141, .box_w = 4, .box_h = 16, .ofs_x = 3, .ofs_y = -2},
    {.bitmap_index = 584, .adv_w = 141, .box_w = 7, .box_h = 16, .ofs_x = 1, .ofs_y = -2},
    {.bitmap_index = 598, .adv_w = 141, .box_w = 3, .box_h = 16, .ofs_x = 3, .ofs_y = -2},
    {.bitmap_index = 604, .adv_w = 141, .box_w = 7, .box_h = 7, .ofs_x = 1, .ofs_y = 5},
    {.bitmap_index = 611, .adv_w = 141, .box_w = 7, .box_h = 2, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 613, .adv_w = 141, .box_w = 3, .box_h = 4, .ofs_x = 3, .ofs_y = 11},
    {.bitmap_index = 615, .adv_w = 141, .box_w = 7, .box_h = 9, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 623, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 635, .adv_w = 141, .box_w = 7, .box_h = 9, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 643, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 655, .adv_w = 141, .box_w = 8, .box_h = 9, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 664, .adv_w = 141, .box_w = 6, .box_h = 13, .ofs_x = 2, .ofs_y = 0},
    {.bitmap_index = 674, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = -4},
    {.bitmap_index = 686, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 698, .adv_w = 141, .box_w = 6, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 708, .adv_w = 141, .box_w = 5, .box_h = 17, .ofs_x = 2, .ofs_y = -4},
    {.bitmap_index = 719, .adv_w = 141, .box_w = 8, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 732, .adv_w = 141, .box_w = 6, .box_h = 13, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 742, .adv_w = 141, .box_w = 7, .box_h = 9, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 750, .adv_w = 141, .box_w = 7, .box_h = 9, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 758, .adv_w = 141, .box_w = 7, .box_h = 9, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 766, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = -4},
    {.bitmap_index = 778, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = -4},
    {.bitmap_index = 790, .adv_w = 141, .box_w = 7, .box_h = 9, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 798, .adv_w = 141, .box_w = 6, .box_h = 9, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 805, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 817, .adv_w = 141, .box_w = 7, .box_h = 9, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 825, .adv_w = 141, .box_w = 7, .box_h = 9, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 833, .adv_w = 141, .box_w = 7, .box_h = 9, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 841, .adv_w = 141, .box_w = 6, .box_h = 9, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 848, .adv_w = 141, .box_w = 7, .box_h = 13, .ofs_x = 1, .ofs_y = -4},
    {.bitmap_index = 860, .adv_w = 141, .box_w = 7, .box_h = 9, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 868, .adv_w = 141, .box_w = 6, .box_h = 16, .ofs_x = 2, .ofs_y = -2},
    {.bitmap_index = 880, .adv_w = 141, .box_w = 2, .box_h = 16, .ofs_x = 3, .ofs_y = -2},
    {.bitmap_index = 884, .adv_w = 141, .box_w = 6, .box_h = 16, .ofs_x = 2, .ofs_y = -2},
    {.bitmap_index = 896, .adv_w = 141, .box_w = 7, .box_h = 7, .ofs_x = 1, .ofs_y = 4}
};

/*---------------------
 *  CHARACTER MAPPING
 *--------------------*/



/*Collect the unicode lists and glyph_id offsets*/
static const lv_font_fmt_txt_cmap_t cmaps[] =
{
    {
        .range_start = 32, .range_length = 95, .glyph_id_start = 1,
        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0, .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY
    }
};



/*--------------------
 *  ALL CUSTOM DATA
 *--------------------*/

#if LVGL_VERSION_MAJOR == 8
/*Store all the custom data of the font*/
static  lv_font_fmt_txt_glyph_cache_t cache;
#endif

#if LVGL_VERSION_MAJOR >= 8
static const lv_font_fmt_txt_dsc_t font_dsc = {
#else
static lv_font_fmt_txt_dsc_t font_dsc = {
#endif
    .glyph_bitmap = glyph_bitmap,
    .glyph_dsc = glyph_dsc,
    .cmaps = cmaps,
    .kern_dsc = NULL,
    .kern_scale = 0,
    .cmap_num = 1,
    .bpp = 1,
    .kern_classes = 0,
    .bitmap_format = 0,
#if LVGL_VERSION_MAJOR == 8
    .cache = &cache
#endif
};



/*-----------------
 *  PUBLIC FONT
 *----------------*/

/*Initialize a public general font descriptor*/
#if LVGL_VERSION_MAJOR >= 8
const lv_font_t vt323_22 = {
#else
lv_font_t vt323_22 = {
#endif
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,    /*Function pointer to get glyph's data*/
    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,    /*Function pointer to get glyph's bitmap*/
    .line_height = 19,          /*The maximum line height required by the font*/
    .base_line = 4,             /*Baseline measured from the bottom of the line*/
#if !(LVGL_VERSION_MAJOR == 6 && LVGL_VERSION_MINOR == 0)
    .subpx = LV_FONT_SUBPX_NONE,
#endif
#if LV_VERSION_CHECK(7, 4, 0) || LVGL_VERSION_MAJOR >= 8
    .underline_position = -3,
    .underline_thickness = 1,
#endif
    .dsc = &font_dsc,          /*The custom font data. Will be accessed by `get_glyph_bitmap/dsc` */
#if LV_VERSION_CHECK(8, 2, 0) || LVGL_VERSION_MAJOR >= 9
    .fallback = NULL,
#endif
    .user_data = NULL,
};



#endif /*#if VT323_22*/

