#include "keypad.h"

void web_keypad_reset(struct web_keypad *state, enum web_keypad_mode mode)
{
    *state = (struct web_keypad){ .mode = mode };
}

static bool active(struct web_keypad *state, WPEView *view)
{
    if (view && wpe_view_get_mapped(view) && wpe_view_get_has_focus(view)) return true;
    web_keypad_reset(state, WEB_KEYPAD_BROWSE);
    return false;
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

// Send a wheel step over the middle of the page. Arrow keys belong to
// WebKit spatial focus, so scrolling must not synthesize more arrows.
static void scroll_page(WPEView *view, uint32_t now, enum handset_key key)
{
    int dx = key == HS_DIGIT_4 ? 2 : key == HS_DIGIT_6 ? -2 : 0;
    int dy = key == HS_DIGIT_2 ? 3 : key == HS_DIGIT_8 ? -3 : 0;
    WPEEvent *event = wpe_event_scroll_new(view, WPE_INPUT_SOURCE_MOUSE, now, 0,
        dx, dy, FALSE, FALSE, wpe_view_get_width(view) / 2, wpe_view_get_height(view) / 2);
    wpe_view_event(view, event);
    wpe_event_unref(event);
}

static void character(WPEView *view, uint32_t now, char c, bool upper)
{
    static const unsigned char letters[] = {
        KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I,
        KEY_J, KEY_K, KEY_L, KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R,
        KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z
    };
    // Printable US-ASCII keysyms equal their character codes.
    if (c >= 'a' && c <= 'z')
        stroke(view, now, letters[c - 'a'], upper ? c - 'a' + 'A' : c, upper);
    else if (c >= '0' && c <= '9')
        stroke(view, now, c == '0' ? KEY_0 : KEY_1 + c - '1', c, false);
    else {
        static const struct { char sym; unsigned char code; bool shift; } symbols[] = {
            { ' ', KEY_SPACE, false }, { '.', KEY_DOT, false }, { ',', KEY_COMMA, false },
            { '!', KEY_1, true }, { '?', KEY_SLASH, true }, { '#', KEY_3, true },
            { '*', KEY_8, true }, { '@', KEY_2, true }, { '+', KEY_EQUAL, true }, { '-', KEY_MINUS, false },
            { '/', KEY_SLASH, false }, { ':', KEY_SEMICOLON, true }, { '_', KEY_MINUS, true }
        };
        for (unsigned i = 0; i < G_N_ELEMENTS(symbols); ++i)
            if (symbols[i].sym == c) {
                stroke(view, now, symbols[i].code, c, symbols[i].shift);
                return;
            }
    }
}

static const char *choices(enum handset_key key)
{
    static const char *const digits[] = {
        " 0", ".,!?1/:_", "abc2", "def3", "ghi4", "jkl5", "mno6", "pqrs7", "tuv8", "wxyz9"
    };
    return key == HS_STAR ? "*#@+-" : digits[key - HS_DIGIT_0];
}

static void commit(struct web_keypad *state, WPEView *view, uint32_t now)
{
    char c = choices(state->pending)[state->index];
    state->pending = HS_NONE;
    character(view, now, c, state->uppercase);
}

bool web_keypad_tick(struct web_keypad *state, WPEView *view, uint32_t now)
{
    if (!state->pending || !active(state, view) || now - state->since_ms < WEB_KEYPAD_TAP_MS)
        return false;
    commit(state, view, now);
    return true;
}

bool web_keypad_press(struct web_keypad *state, WPEView *view, enum handset_key key, uint32_t now)
{
    switch (key) {
    case HS_CLOSED: case HS_OPENED: case HS_CALL: case HS_END: case HS_POWER:
        web_keypad_reset(state, WEB_KEYPAD_BROWSE);
        return false;
    case HS_UP: case HS_DOWN: case HS_LEFT: case HS_RIGHT: case HS_OK: case HS_BACK:
    case HS_STAR: case HS_HASH:
        break;
    default:
        if ((key < HS_DIGIT_0 || key > HS_DIGIT_9) &&
            (key < HS_HOLD_0 || key > HS_HOLD_9)) return false;
    }
    if (!active(state, view)) return false;
    bool editing = state->mode != WEB_KEYPAD_BROWSE;
    bool digit = key >= HS_DIGIT_0 && key <= HS_DIGIT_9;
    // A multi-tap character stays local until settled. Cycling never edits
    // previously committed page content or sends a speculative Backspace.
    if (state->pending && now - state->since_ms < WEB_KEYPAD_TAP_MS) {
        if (key == HS_BACK) {
            state->pending = HS_NONE;
            return true;
        }
        if (key == state->pending) {
            if (!choices(key)[++state->index]) state->index = 0;
            state->since_ms = now;
            return true;
        }
    }
    bool held = key >= HS_HOLD_0 && key <= HS_HOLD_9;
    enum handset_key tapped = held ? key - HS_HOLD_0 + HS_DIGIT_0 : HS_NONE;
    bool scrolls = !editing && (tapped == HS_DIGIT_2 || tapped == HS_DIGIT_8 || tapped == HS_DIGIT_4 || tapped == HS_DIGIT_6);
    // The press came first. In text the digit replaces its letter. Elsewhere it was the digit.
    if (held && state->mode != WEB_KEYPAD_TEXT && !scrolls) return true;
    if (held && state->pending == tapped) {
        if (state->index) --state->index; // That one was settled before the press
        else state->pending = HS_NONE;
    }
    if (state->pending) commit(state, view, now);
    if (!editing && (key == HS_DIGIT_2 || key == HS_DIGIT_8 ||
                     key == HS_DIGIT_4 || key == HS_DIGIT_6))
        scroll_page(view, now, key);
    else if (held)
        character(view, now, '0' + key - HS_HOLD_0, false);
    else if (state->mode == WEB_KEYPAD_TEXT && (digit || key == HS_STAR)) {
        state->pending = key;
        state->index = 0;
        state->since_ms = now;
    } else if (state->mode == WEB_KEYPAD_TEXT && key == HS_HASH)
        state->uppercase = !state->uppercase;
    else if (digit || key == HS_STAR || key == HS_HASH)
        character(view, now, digit ? '0' + key - HS_DIGIT_0 : key == HS_STAR ? '*' : '#', false);
    else if (!editing && !state->anchored && key >= HS_UP && key <= HS_RIGHT) {
        // A freshly loaded document has no spatial origin. Start on a
        // real control instead of letting the first arrow scroll the page.
        state->anchored = true;
        stroke(view, now, KEY_TAB, WPE_KEY_Tab, key == HS_LEFT || key == HS_UP);
    } else if (editing && (key == HS_UP || key == HS_DOWN))
        stroke(view, now, KEY_TAB, WPE_KEY_Tab, key == HS_UP);
    else if (key == HS_UP)
        stroke(view, now, KEY_UP, WPE_KEY_Up, false);
    else if (key == HS_DOWN)
        stroke(view, now, KEY_DOWN, WPE_KEY_Down, false);
    else if (key == HS_LEFT)
        stroke(view, now, KEY_LEFT, WPE_KEY_Left, false);
    else if (key == HS_RIGHT)
        stroke(view, now, KEY_RIGHT, WPE_KEY_Right, false);
    else if (key == HS_OK)
        stroke(view, now, KEY_ENTER, WPE_KEY_Return, false);
    else if (key == HS_BACK && editing)
        stroke(view, now, KEY_BACKSPACE, WPE_KEY_BackSpace, false);
    else
        return false;
    return true;
}
