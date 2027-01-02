// Compile against real WPE Platform headers. Only the event sink is local.
// This checks the events delivered to WPE, not DOM focus or site support.
#include "../../native/web/keypad.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static GObject opaque;
#define VIEW ((WPEView *)&opaque)
static bool mapped = true, focused = true;
static struct web_keypad pad;
static struct _WPEEvent {
    WPEEventType type;
    uint32_t time;
    WPEModifiers mods;
    unsigned code, sym;
    double x, y;
} events[8], sent[64];
static unsigned made, released, count, consumed;
static double wheel_x = 120, wheel_y = 130, drag_x, drag_y;

gboolean wpe_view_get_mapped(WPEView *view) { assert(view == VIEW); return mapped; }
gboolean wpe_view_get_has_focus(WPEView *view) { assert(view == VIEW); return focused; }
int wpe_view_get_width(WPEView *view) { assert(view == VIEW); return 240; }
int wpe_view_get_height(WPEView *view) { assert(view == VIEW); return 260; }

static WPEEvent *make(struct _WPEEvent event)
{
    assert(made - released < G_N_ELEMENTS(events));
    WPEEvent *slot = &events[made++ % G_N_ELEMENTS(events)];
    *slot = event;
    return slot;
}

WPEEvent *wpe_event_scroll_new(WPEView *view, WPEInputSource source, guint32 time,
                               WPEModifiers mods, double dx, double dy, gboolean precise,
                               gboolean stop, double x, double y)
{
    assert(view == VIEW && source == WPE_INPUT_SOURCE_MOUSE && !mods && !precise && !stop && x == wheel_x && y == wheel_y);
    return make((struct _WPEEvent){ .type = WPE_EVENT_SCROLL, .time = time, .x = dx, .y = dy });
}

WPEEvent *wpe_event_keyboard_new(WPEEventType type, WPEView *view, WPEInputSource source,
                                 guint32 time, WPEModifiers mods, guint code, guint sym)
{
    assert(view == VIEW && source == WPE_INPUT_SOURCE_KEYBOARD);
    return make((struct _WPEEvent){ .type = type, .time = time, .mods = mods, .code = code, .sym = sym });
}

WPEEvent *wpe_event_pointer_move_new(WPEEventType type, WPEView *view, WPEInputSource source, guint32 time,
                                     WPEModifiers mods, double x, double y, double dx, double dy)
{
    assert(view == VIEW && source == WPE_INPUT_SOURCE_MOUSE);
    drag_x += dx;
    drag_y += dy;
    return make((struct _WPEEvent){ .type = type, .time = time, .mods = mods, .x = x, .y = y });
}

WPEEvent *wpe_event_pointer_button_new(WPEEventType type, WPEView *view, WPEInputSource source, guint32 time,
                                       WPEModifiers mods, guint button, double x, double y, guint presses)
{
    assert(view == VIEW && source == WPE_INPUT_SOURCE_MOUSE && button == WPE_BUTTON_PRIMARY);
    assert(presses == (type == WPE_EVENT_POINTER_DOWN));
    return make((struct _WPEEvent){ .type = type, .time = time, .mods = mods, .x = x, .y = y });
}

void wpe_view_event(WPEView *view, WPEEvent *event)
{
    assert(view == VIEW && count < G_N_ELEMENTS(sent));
    sent[count++] = *event;
}

void wpe_event_unref(WPEEvent *event)
{
    assert(event && released < made);
    ++released;
}

static void pair(unsigned code, unsigned sym, bool shift, uint32_t time)
{
    assert(made == released && consumed + 2 <= count);
    for (int i = 0; i < 2; ++i) {
        WPEEvent event = sent[consumed++];
        assert(event.type == (i ? WPE_EVENT_KEYBOARD_KEY_UP : WPE_EVENT_KEYBOARD_KEY_DOWN));
        assert(event.code == code && event.sym == sym && event.time == time);
        assert(event.mods == (shift ? WPE_MODIFIER_KEYBOARD_SHIFT : 0));
    }
    if (consumed == count) consumed = count = 0;
}

static void press(enum handset_key key, uint32_t time)
{
    assert(web_keypad_press(&pad, VIEW, key, time));
}

static void wheel(enum handset_key key, int dx, int dy)
{
    press(key, 81);
    assert(made == released && count == 1 && sent[0].type == WPE_EVENT_SCROLL && sent[0].time == 81);
    assert(sent[0].x == dx && sent[0].y == dy);
    count = 0;
}

static void nothing(void) { assert(made == released && !count); }

int main(void)
{
    // XKB codes are independent of the raw Nokia scan codes.
    press(HS_UP, 10);      pair(111, WPE_KEY_Up, false, 10);
    press(HS_DOWN, 20);    pair(116, WPE_KEY_Down, false, 20);
    press(HS_LEFT, 30);    pair(113, WPE_KEY_Left, false, 30);
    press(HS_RIGHT, 40);   pair(114, WPE_KEY_Right, false, 40);
    press(HS_OK, 50);      pair(36, WPE_KEY_Return, false, 50);
    press(HS_HOLD_2, 60);  pair(110, WPE_KEY_Home, false, 60);
    press(HS_HOLD_8, 70);  pair(115, WPE_KEY_End, false, 70);
    wheel(HS_DIGIT_2, 0, 3);
    wheel(HS_DIGIT_8, 0, -3);
    wheel(HS_DIGIT_4, 2, 0);
    wheel(HS_DIGIT_6, -2, 0);
    static const enum handset_key others[] = { HS_DIGIT_0, HS_DIGIT_1, HS_DIGIT_5, HS_HOLD_5, HS_STAR, HS_HASH,
        HS_BACK, HS_LEFT_SOFT, HS_RIGHT_SOFT, HS_CALL, HS_END, HS_POWER, HS_CLOSED, HS_NONE };
    for (size_t i = 0; i < G_N_ELEMENTS(others); ++i) assert(!web_keypad_press(&pad, VIEW, others[i], 80));
    nothing();

    // In a field each digit is a digit.
    pad.field = true;
    press(HS_DIGIT_0, 90); pair(19, '0', false, 90);
    press(HS_DIGIT_2, 91); pair(11, '2', false, 91);
    press(HS_DIGIT_9, 92); pair(18, '9', false, 92);
    pad = (struct web_keypad){0};

    web_keypad_tab(VIEW, false, 100); pair(23, WPE_KEY_Tab, false, 100);
    web_keypad_tab(VIEW, true, 101);  pair(23, WPE_KEY_Tab, true, 101);

    // A tap goes to its point, and no pointer stays behind.
    web_keypad_tap(VIEW, 12.5, 200, 110);
    static const WPEEventType tap[] = { WPE_EVENT_POINTER_MOVE, WPE_EVENT_POINTER_DOWN, WPE_EVENT_POINTER_UP, WPE_EVENT_POINTER_LEAVE };
    assert(made == released && count == G_N_ELEMENTS(tap));
    for (unsigned i = 0; i < count; ++i) {
        assert(sent[i].type == tap[i] && sent[i].time == 110);
        assert(i == 3 ? sent[i].x < 0 && sent[i].y < 0 : sent[i].x == 12.5 && sent[i].y == 200);
        assert(sent[i].mods == (i == 1 ? WPE_MODIFIER_POINTER_BUTTON1 : 0));
    }
    count = 0;

    // A finger that the owner moves: it stays down while it moves, and says so.
    static const struct { char what; WPEEventType type; double x; WPEModifiers mods; } slide[] = {
        { 'm', WPE_EVENT_POINTER_MOVE, 30, 0 }, { 'p', WPE_EVENT_POINTER_DOWN, 30, WPE_MODIFIER_POINTER_BUTTON1 },
        { 'm', WPE_EVENT_POINTER_MOVE, 46, WPE_MODIFIER_POINTER_BUTTON1 }, { 'r', WPE_EVENT_POINTER_UP, 46, 0 },
        { 'm', WPE_EVENT_POINTER_MOVE, 60, 0 }, { 'l', WPE_EVENT_POINTER_LEAVE, -1, 0 }
    };
    for (unsigned i = 0; i < G_N_ELEMENTS(slide); ++i) web_keypad_point(VIEW, slide[i].what, slide[i].x, 120, 111);
    assert(made == released && count == G_N_ELEMENTS(slide));
    for (unsigned i = 0; i < count; ++i) assert(sent[i].type == slide[i].type && sent[i].x == slide[i].x && sent[i].mods == slide[i].mods);
    count = 0;

    // A finger pulls a map, rests so that it doesn't glide on, and is gone.
    drag_x = drag_y = 0;
    int step = 0;
    while (web_keypad_drag(VIEW, 120, 130, 80, -40, step, 111)) assert(++step < 20);
    assert(made == released && count == (unsigned)step + 2 && drag_x == 80 && drag_y == -40);
    assert(sent[0].type == WPE_EVENT_POINTER_DOWN && sent[0].x == 120 && sent[0].y == 130);
    for (unsigned i = 1; i + 2 < count; ++i) {
        assert(sent[i].type == WPE_EVENT_POINTER_MOVE && sent[i].mods == WPE_MODIFIER_POINTER_BUTTON1);
        assert(sent[i].x >= sent[i-1].x && sent[i].y <= sent[i-1].y);
    }
    assert(sent[count-3].x == sent[count-4].x && sent[count-2].type == WPE_EVENT_POINTER_UP && !sent[count-2].mods);
    assert(sent[count-2].x == 200 && sent[count-2].y == 90 && sent[count-1].type == WPE_EVENT_POINTER_LEAVE);
    count = 0;
    // # zooms in on the same point, and * out.
    wheel_x = 50;
    web_keypad_wheel(VIEW, 50, 130, true, 112);
    web_keypad_wheel(VIEW, 50, 130, false, 113);
    assert(made == released && count == 2 && sent[0].y == 3 && sent[1].y == -3);
    wheel_x = 120;
    count = 0;

    // Text from the phone's editor.
    web_keypad_type(VIEW, "aZ 1?@\b\n\x1b\x1c\x1d", 120);
    pair(38, 'a', false, 120);
    pair(52, 'Z', true, 120);
    pair(65, ' ', false, 120);
    pair(10, '1', false, 120);
    pair(61, '?', true, 120);
    pair(11, '@', true, 120);
    pair(22, WPE_KEY_BackSpace, false, 120);
    pair(36, WPE_KEY_Return, false, 120);
    pair(9, WPE_KEY_Escape, false, 120);
    pair(113, WPE_KEY_Left, false, 120);
    pair(114, WPE_KEY_Right, false, 120);
    web_keypad_type(VIEW, "\u00e9\u00a3\u20ac", 130);
    for (unsigned i = 0; i < count; ++i) assert(sent[i].code != 38 && sent[i].code != 9);
    unsigned code = sent[0].code;
    pair(code, 0xe9, false, 130);
    pair(code, 0xa3, false, 130);
    pair(code, 0x010020ac, false, 130);
    web_keypad_type(VIEW, "\xff" "a", 140);
    web_keypad_type(VIEW, "\x01\x7f", 140);
    nothing();

    // A page that isn't on the screen gets nothing.
    for (int i = 0; i < 2; ++i) {
        mapped = i;
        focused = !i;
        assert(!web_keypad_press(&pad, VIEW, HS_OK, 150));
        web_keypad_tap(VIEW, 1, 1, 150);
        web_keypad_tab(VIEW, false, 150);
        web_keypad_type(VIEW, "a", 150);
    }
    assert(!web_keypad_press(&pad, NULL, HS_OK, 150));
    nothing();
    puts("OPENFLIP_WPE_KEYPAD_OK");
}
