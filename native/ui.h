// Drawing kit shared by every native screen. A screen says what it shows.
// Themes, fonts, icon styles and pixel positions stay in ui.c. Nothing here
// calls Linux, so the PC and WebAssembly builds draw the same pixels.
#pragma once
#include "ui/icons.h"
#include "keys.h"
#include <stdbool.h>
#include <stdint.h>

// The status bar ends at UI_TOP and the softkeys begin at UI_BOTTOM.
enum { UI_W = 240, UI_H = 320, UI_COVER_H = 240, UI_TOP = 28, UI_BOTTOM = 288, UI_PAD = 12 };
enum ui_theme_id { UI_MATRIX, UI_ONE_BIT, UI_MINIMAL, UI_THEMES };
enum ui_font { UI_SMALL, UI_BODY, UI_BOLD, UI_DIGITS, UI_FONTS };
enum ui_tone { UI_INK, UI_ACCENT, UI_MUTED, UI_ALERT, UI_LINE, UI_FIELD, UI_BG, UI_SELECT, UI_ON_SELECT, UI_TONES };
enum ui_align { UI_LEFT, UI_CENTRE, UI_RIGHT };
enum ui_size { UI_S, UI_M, UI_L };   // 12 or 16, 24 and 36 pixels

// The shell refreshes this before a draw. -1 means unknown or absent.
struct ui_status {
    int battery, signal, wifi;       // percent, 0..4 bars, 0..3 bars
    bool charging, silent, alarm, bluetooth, flight, torch;
    int missed, unread, mails;       // How many of each wait
    enum ui_icon waiting[5];         // Signs of what waits, after the mark. Only where there's no title.
    int waiting_count;
    const char *network;             // "4G", or NULL
    const char *notice;              // Replaces the icons, for warnings and tests
    bool notice_alert;
};
extern struct ui_status ui_status;

extern void (*ui_watch)(const char *text, bool cut); // For the tests: each text, and if its place is too small
void ui_init(void);                  // Creates the LVGL display once
void ui_theme(enum ui_theme_id theme, bool large_text);
const char *ui_theme_name(int theme);
uint32_t ui_colour(enum ui_tone tone);
uint16_t *ui_frame(void);            // RGB565, 240 x 320 or 240 x 240

// One frame. The title takes the left of the status bar. NULL shows the mark.
void ui_begin(bool cover, const char *title);
void ui_title(const char *title);    // A page within an app renames the bar
void ui_title_site(const char *site); // The end of a long one says who owns it
void ui_end(void);
void ui_splash(const char *caption, int x, bool cursor);   // The whole start frame
// These three translate their texts. Only a detail may be the owner's own words,
// so that needs its own T().
void ui_note(const char *text);      // A short remark over the end of the page
// What the left softkey, the centre key and the right softkey do. The centre
// key always acts on the selection. NULL leaves a place empty. "+" and "-" at the
// sides are drawn as signs.
void ui_keys(const char *left, const char *centre, const char *right);
void ui_keys_around(const char *left, const char *text, const char *right); // The text is no key, and is shown as it is

// One line, cut with an ellipsis. Returns the y below it.
int ui_text(int x, int y, int w, enum ui_align align, enum ui_font font, enum ui_tone tone, const char *text);
// Wrapped text. Returns the y below it. Lines under UI_BOTTOM are cut.
int ui_para(int x, int y, int w, enum ui_align align, enum ui_font font, enum ui_tone tone, const char *text);
int ui_width(enum ui_font font, const char *text);
int ui_height(enum ui_font font);
int ui_para_height(int w, enum ui_font font, const char *text);
// The bytes of a text that go on its first row, if it's wrapped at w. The space or
// the line break after them isn't counted.
int ui_row_bytes(int w, enum ui_font font, const char *text);
void ui_fill(int x, int y, int w, int h, enum ui_tone tone);
void ui_select(int x, int y, int w, int h);       // the highlight behind a selection
void ui_box(int x, int y, int w, int h, enum ui_tone tone);      // outline
void ui_bar(int x, int y, int w, int h, int value, int max);     // level or progress
void ui_dots(int y, int filled, int total);               // centred PIN progress
// Types or deletes a digit of a PIN with room for max of them. True if it changed.
bool ui_digits_key(char *digits, int max, enum handset_key key);
void ui_icon(int x, int y, enum ui_size size, enum ui_icon icon, enum ui_tone tone);
// A code as wide as the screen, over the status bar, since a small one is hard to
// read. Returns the y below it, where two lines fit.
int ui_qr(const char *text);
// A finished picture, such as a web page. It must stay valid until ui_end().
// A frame has room for 16 of them.
void ui_image(int x, int y, int w, int h, const uint16_t *rgb565);
// Gives a small picture the theme's look: shades of green, or ink on paper. Points of
// the colour UI_CLEAR let the page through, in every theme.
enum { UI_CLEAR = 0x0821 };
void ui_tint(int w, int h, uint16_t *rgb565);
void ui_notches(int y);              // In both edges, as where a ticket is torn
void ui_ring(int x, int y, int w, int h);  // Around the chosen one of several pictures
// One in the middle of the whole screen. With bars, the status bar and the softkeys
// lie over it. Without them there is only the picture, so don't draw any keys.
void ui_full(int w, int h, const uint16_t *rgb565, bool bars);
void ui_bare(void);                  // The whole screen is empty, also where the bars were
// Over the top of such a picture: a line of text with a thin bar below it. Across, both
// lie like a film that is turned to the right.
void ui_over(const char *text, bool paused, int value, int max, bool across);
int ui_page_end(void);               // UI_BOTTOM, or UI_H below a picture without bars
// An empty, offline or unavailable screen. Detail may be NULL.
void ui_empty(enum ui_icon icon, const char *title, const char *detail);
// A question with its consequence. The centre key confirms.
void ui_confirm(enum ui_icon icon, const char *question, const char *detail);

// UI_HERE is the pin for where this phone is. Questions and messages about that have it too, as UI_ICON_PIN.
enum ui_mark { UI_NO_MARK, UI_ON, UI_OFF, UI_CHOSEN, UI_NOT_CHOSEN, UI_MORE, UI_HERE };
struct ui_row {
    enum ui_icon icon;               // UI_ICON_NONE starts the text at the edge
    const char *text, *detail, *tag; // detail needs two lines, tag sits right
    enum ui_mark mark;
    bool dim;                        // unavailable, still selectable to say why
    bool strong;                     // unread
    int level, max;                  // a small bar at the right if max isn't 0
    enum ui_icon sign;               // a small one at the end of the detail. 0 is none
};
struct ui_list { int count, selected, first; };  // selected -1 draws no highlight
// True if the key moved the selection. Both ends wrap. Never takes OK.
bool ui_list_key(struct ui_list *list, enum handset_key key);
// A digit goes to the next row that starts with one of its letters. In a list so long that it would take too many
// presses, it goes to the first row of the next letter.
bool ui_list_jump(struct ui_list *list, enum handset_key key, bool by_letter, const char *(*name)(int i));
// Seven single or five double rows fill the screen. The callback fills in row i.
void ui_list_draw(struct ui_list *list, int lines, void (*row)(int i, struct ui_row *out, void *ctx), void *ctx);
int ui_list_top(int count);          // Where so many single rows begin, if they end at the softkeys
// The same between two heights, below a heading of the screen's own.
void ui_list_draw_in(struct ui_list *list, int lines, int top, int bottom,
                     void (*row)(int i, struct ui_row *out, void *ctx), void *ctx);
// For a list that isn't only rows: how high one is, one alone with a line below it or
// with room for the bar at the right, and that bar. First and visible are of count.
int ui_list_step(int lines);
void ui_list_row(int y, int lines, struct ui_row row, bool selected, bool rule, bool scroll);
void ui_scroll(int top, int bottom, int first, int visible, int count);

// Text entry. The caller owns the buffer. Hold a key for its digit, # changes
// between small letters and capitals, * opens the symbols and 0 is a space.
// Tap a key for its next letter. With predict, one press for each letter is
// enough: Up and Down change the word in hand, and any other key takes it.
enum ui_mode { UI_ABC_ONCE, UI_LOWER, UI_UPPER }; // The first is one capital
enum ui_edit { UI_EDIT_IGNORED, UI_EDIT_CHANGED, UI_EDIT_DONE, UI_EDIT_CANCEL };
struct ui_editor {
    char *text;
    int size, cursor;                // bytes, including the final zero
    enum ui_mode mode;
    bool secret, multiline, digits;  // digits: a number at every press, no letters
    bool predict;                    // never where a password goes
    bool emoji;                      // * opens them, and once more the symbols
    int symbol, choice;
    bool faces;                      // the symbols on the screen are emoji
    enum handset_key pending, done;  // the letter in hand, and the one that time has settled
    int64_t due;
    const char *error;
    char keys[24], before[24];       // those of the word in hand, and of the one before a full stop
    int offer, start;                // which word is shown, and where a word that is spelled began
    unsigned capitals;               // one bit for each key
    bool spell, once;
};
void ui_editor_open(struct ui_editor *e, char *text, int size);
enum ui_edit ui_editor_key(struct ui_editor *e, enum handset_key key, int64_t now);
int64_t ui_editor_due(const struct ui_editor *e);    // time of the next change, or 0
bool ui_editor_tick(struct ui_editor *e, int64_t now);
bool ui_editor_holds(const struct ui_editor *e);     // pass to handset_digit_holds()
void ui_editor_draw(const struct ui_editor *e, int y, int h);
// The line below a field: the entry mode, word offers or the error.
void ui_editor_hint(const struct ui_editor *e, int y);
