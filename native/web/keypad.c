#include "keypad.h"
#include <glib.h>
#include <linux/input-event-codes.h>

static bool active(WPEView *view)
{
    return view && wpe_view_get_mapped(view) && wpe_view_get_has_focus(view);
}

// handset_poll reports presses and D-pad repeats only. Each becomes a full
// keystroke. The WPE DRM and Wayland seats use XKB keycodes (evdev + 8).
static void stroke(WPEView *view, uint32_t now, unsigned code, unsigned sym, bool shift)
{
    const WPEEventType types[] = { WPE_EVENT_KEYBOARD_KEY_DOWN, WPE_EVENT_KEYBOARD_KEY_UP };
    for (unsigned i = 0; i < 2; i++) {
        WPEEvent *event = wpe_event_keyboard_new(types[i], view, WPE_INPUT_SOURCE_KEYBOARD, now,
            shift ? WPE_MODIFIER_KEYBOARD_SHIFT : 0, code + 8, sym);
        wpe_view_event(view, event);
        wpe_event_unref(event);
    }
}

void web_keypad_tab(WPEView *view, bool back, uint32_t now)
{
    if (active(view)) stroke(view, now, KEY_TAB, WPE_KEY_Tab, back);
}

void web_keypad_point(WPEView *view, char what, double x, double y, uint32_t now)
{
    static double before[2];
    static bool held;
    if (!active(view)) return;
    if (what == 'p' || what == 'r') held = what == 'p';
    WPEModifiers modifiers = held ? WPE_MODIFIER_POINTER_BUTTON1 : 0;
    WPEEvent *event = what == 'm'
        ? wpe_event_pointer_move_new(WPE_EVENT_POINTER_MOVE, view, WPE_INPUT_SOURCE_MOUSE, now, modifiers, x, y, x - before[0], y - before[1])
        : what == 'l' ? wpe_event_pointer_move_new(WPE_EVENT_POINTER_LEAVE, view, WPE_INPUT_SOURCE_MOUSE, now, 0, -1, -1, 0, 0)
        : wpe_event_pointer_button_new(held ? WPE_EVENT_POINTER_DOWN : WPE_EVENT_POINTER_UP, view, WPE_INPUT_SOURCE_MOUSE, now, modifiers,
                                       WPE_BUTTON_PRIMARY, x, y, held);
    before[0] = x;
    before[1] = y;
    wpe_view_event(view, event);
    wpe_event_unref(event);
}

void web_keypad_tap(WPEView *view, double x, double y, uint32_t now)
{
    // Nothing stays hovered, as after a finger.
    for (const char *step = "mprl"; *step; ++step) web_keypad_point(view, *step, x, y, now);
}

bool web_keypad_drag(WPEView *view, double x, double y, double dx, double dy, int step, uint32_t now)
{
    // Resting before it lifts keeps a map from gliding on.
    enum { MOVES = 5, REST = 3 };
    if (!active(view)) return false;
    bool down = !step, up = step > MOVES + REST;
    double part = MIN(step, MOVES) / (double)MOVES, before = MIN(MAX(step - 1, 0), MOVES) / (double)MOVES;
    x += dx * part;
    y += dy * part;
    WPEEvent *event = down || up
        ? wpe_event_pointer_button_new(up ? WPE_EVENT_POINTER_UP : WPE_EVENT_POINTER_DOWN, view, WPE_INPUT_SOURCE_MOUSE, now,
                                       up ? 0 : WPE_MODIFIER_POINTER_BUTTON1, WPE_BUTTON_PRIMARY, x, y, down)
        : wpe_event_pointer_move_new(WPE_EVENT_POINTER_MOVE, view, WPE_INPUT_SOURCE_MOUSE, now, WPE_MODIFIER_POINTER_BUTTON1,
                                     x, y, dx * (part - before), dy * (part - before));
    wpe_view_event(view, event);
    wpe_event_unref(event);
    if (!up) return true;
    event = wpe_event_pointer_move_new(WPE_EVENT_POINTER_LEAVE, view, WPE_INPUT_SOURCE_MOUSE, now, 0, -1, -1, 0, 0);
    wpe_view_event(view, event);
    wpe_event_unref(event);
    return false;
}

static void wheel(WPEView *view, uint32_t now, double x, double y, int dx, int dy)
{
    WPEEvent *event = wpe_event_scroll_new(view, WPE_INPUT_SOURCE_MOUSE, now, 0, dx, dy, FALSE, FALSE, x, y);
    wpe_view_event(view, event);
    wpe_event_unref(event);
}

void web_keypad_wheel(WPEView *view, double x, double y, bool in, uint32_t now)
{
    if (active(view)) wheel(view, now, x, y, 0, in ? 3 : -3);
}

// A wheel step over the middle of the page, whatever has the focus.
static void scroll_page(WPEView *view, uint32_t now, enum handset_key key)
{
    wheel(view, now, wpe_view_get_width(view) / 2, wpe_view_get_height(view) / 2,
          key == HS_DIGIT_4 ? 2 : key == HS_DIGIT_6 ? -2 : 0, key == HS_DIGIT_2 ? 3 : key == HS_DIGIT_8 ? -3 : 0);
}

static void character(WPEView *view, uint32_t now, uint32_t c)
{
    static const unsigned char letters[] = {
        KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I,
        KEY_J, KEY_K, KEY_L, KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R,
        KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z
    };
    // Printable US-ASCII keysyms equal their character codes.
    if (c >= 'a' && c <= 'z') stroke(view, now, letters[c - 'a'], c, false);
    else if (c >= 'A' && c <= 'Z') stroke(view, now, letters[c - 'A'], c, true);
    else if (c >= '0' && c <= '9') stroke(view, now, c == '0' ? KEY_0 : KEY_1 + c - '1', c, false);
    else if (c < 0x80) {
        static const struct { char plain, shifted; unsigned char code; } keys[] = {
            { ' ', 0, KEY_SPACE }, { '.', '>', KEY_DOT }, { ',', '<', KEY_COMMA }, { '/', '?', KEY_SLASH },
            { ';', ':', KEY_SEMICOLON }, { '\'', '"', KEY_APOSTROPHE }, { '-', '_', KEY_MINUS },
            { '=', '+', KEY_EQUAL }, { '[', '{', KEY_LEFTBRACE }, { ']', '}', KEY_RIGHTBRACE },
            { '\\', '|', KEY_BACKSLASH }, { '`', '~', KEY_GRAVE }, { 0, '!', KEY_1 }, { 0, '@', KEY_2 },
            { 0, '#', KEY_3 }, { 0, '$', KEY_4 }, { 0, '%', KEY_5 }, { 0, '^', KEY_6 }, { 0, '&', KEY_7 },
            { 0, '*', KEY_8 }, { 0, '(', KEY_9 }, { 0, ')', KEY_0 }
        };
        for (unsigned i = 0; c && i < G_N_ELEMENTS(keys); ++i)
            if ((char)c == keys[i].plain || (char)c == keys[i].shifted) {
                stroke(view, now, keys[i].code, c, (char)c == keys[i].shifted);
                return;
            }
    } else
        // XKB gives every other character a keysym. No key on a US layout
        // produces one, so the code stays outside the range it describes.
        stroke(view, now, KEY_UNKNOWN, c < 0x100 ? c : 0x01000000 | c, false);
}

void web_keypad_type(WPEView *view, const char *text, uint32_t now)
{
    if (!active(view) || !g_utf8_validate(text, -1, NULL)) return;
    for (; *text; text = g_utf8_next_char(text)) {
        gunichar c = g_utf8_get_char(text);
        if (c == '\b') stroke(view, now, KEY_BACKSPACE, WPE_KEY_BackSpace, false);
        else if (c == '\n') stroke(view, now, KEY_ENTER, WPE_KEY_Return, false);
        else if (c == 0x1b) stroke(view, now, KEY_ESC, WPE_KEY_Escape, false);
        else if (c == 0x1c) stroke(view, now, KEY_LEFT, WPE_KEY_Left, false);
        else if (c == 0x1d) stroke(view, now, KEY_RIGHT, WPE_KEY_Right, false);
        else if (c >= ' ' && c != 127) character(view, now, c);
    }
}

bool web_keypad_press(struct web_keypad *state, WPEView *view, enum handset_key key, uint32_t now)
{
    if (!active(view)) return false;
    if (state->field && key >= HS_DIGIT_0 && key <= HS_DIGIT_9) character(view, now, '0' + key - HS_DIGIT_0);
    else if (key == HS_DIGIT_2 || key == HS_DIGIT_8 || key == HS_DIGIT_4 || key == HS_DIGIT_6)
        scroll_page(view, now, key);
    else if (key == HS_HOLD_2) stroke(view, now, KEY_HOME, WPE_KEY_Home, false);
    else if (key == HS_HOLD_8) stroke(view, now, KEY_END, WPE_KEY_End, false);
    else if (key == HS_OK) stroke(view, now, KEY_ENTER, WPE_KEY_Return, false);
    else if (key == HS_UP) stroke(view, now, KEY_UP, WPE_KEY_Up, false);
    else if (key == HS_DOWN) stroke(view, now, KEY_DOWN, WPE_KEY_Down, false);
    else if (key == HS_LEFT) stroke(view, now, KEY_LEFT, WPE_KEY_Left, false);
    else if (key == HS_RIGHT) stroke(view, now, KEY_RIGHT, WPE_KEY_Right, false);
    else return false;
    return true;
}
