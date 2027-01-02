// Compile against real WPE Platform headers. Only the event sink is local.
// This checks the keystrokes delivered to WPE, not DOM focus or site support.
#include "../../native/web/keypad.h"
#include <assert.h>
#include <stdio.h>

static GObject opaque;
#define VIEW ((WPEView *)&opaque)
static bool mapped = true, focused = true;
static struct web_keypad pad;
static struct _WPEEvent {
    WPEEventType type;
    uint32_t time;
    WPEModifiers mods;
    unsigned code, sym;
} current, sent[64];
static unsigned count, consumed;
static bool allocated;

gboolean wpe_view_get_mapped(WPEView *view) { assert(view == VIEW); return mapped; }
gboolean wpe_view_get_has_focus(WPEView *view) { assert(view == VIEW); return focused; }
int wpe_view_get_width(WPEView *view) { assert(view == VIEW); return 240; }
int wpe_view_get_height(WPEView *view) { assert(view == VIEW); return 304; }

static double scroll_x, scroll_y;

WPEEvent *wpe_event_scroll_new(WPEView *view, WPEInputSource source, guint32 time,
                               WPEModifiers mods, double dx, double dy, gboolean precise,
                               gboolean stop, double x, double y)
{
    assert(!allocated && view == VIEW && source == WPE_INPUT_SOURCE_MOUSE);
    assert(!mods && !precise && !stop && x == 120 && y == 152);
    scroll_x = dx;
    scroll_y = dy;
    current = (WPEEvent){ .type = WPE_EVENT_SCROLL, .time = time };
    allocated = true;
    return &current;
}

WPEEvent *wpe_event_keyboard_new(WPEEventType type, WPEView *view, WPEInputSource source,
                                 guint32 time, WPEModifiers mods, guint code, guint sym)
{
    assert(!allocated && view == VIEW && source == WPE_INPUT_SOURCE_KEYBOARD);
    current = (WPEEvent){ type, time, mods, code, sym };
    allocated = true;
    return &current;
}

void wpe_view_event(WPEView *view, WPEEvent *event)
{
    assert(view == VIEW && event == &current && allocated && count < 64);
    sent[count++] = *event;
}

void wpe_event_unref(WPEEvent *event)
{
    assert(allocated && event == &current);
    allocated = false;
}

static void pair(unsigned code, unsigned sym, WPEModifiers mods, uint32_t time)
{
    assert(!allocated && consumed + 2 <= count);
    for (int i = 0; i < 2; ++i) {
        WPEEvent event = sent[consumed++];
        assert(event.type == (i ? WPE_EVENT_KEYBOARD_KEY_UP : WPE_EVENT_KEYBOARD_KEY_DOWN));
        assert(event.code == code && event.sym == sym && event.mods == mods && event.time == time);
    }
}

static void press(enum handset_key key, uint32_t time)
{
    assert(web_keypad_press(&pad, VIEW, key, time));
}

static void wheel(enum handset_key key, int dx, int dy)
{
    press(key, 81);
    assert(!allocated && count == consumed + 1);
    assert(sent[consumed].type == WPE_EVENT_SCROLL && sent[consumed].time == 81);
    ++consumed;
    assert(scroll_x == dx && scroll_y == dy);
}

int main(void)
{
    // Offline host-form.html: Right, 1, 9, Tab, Enter. XKB codes are independent
    // of the raw Nokia scan codes.
    press(HS_RIGHT, 10);   pair(23, WPE_KEY_Tab, 0, 10);
    assert(pad.anchored);
    press(HS_RIGHT, 11);   pair(114, WPE_KEY_Right, 0, 11);
    web_keypad_reset(&pad, WEB_KEYPAD_NUMBER);
    press(HS_DIGIT_1, 20); pair(10, '1', 0, 20);
    press(HS_DIGIT_9, 30); pair(18, '9', 0, 30);
    press(HS_DOWN, 40);    pair(23, WPE_KEY_Tab, 0, 40);
    web_keypad_reset(&pad, WEB_KEYPAD_BROWSE);
    press(HS_OK, 50);      pair(36, WPE_KEY_Return, 0, 50);
    press(HS_LEFT, 55);    pair(23, WPE_KEY_Tab, WPE_MODIFIER_KEYBOARD_SHIFT, 55);
    press(HS_LEFT, 60);    pair(113, WPE_KEY_Left, 0, 60);
    press(HS_UP, 70);      pair(111, WPE_KEY_Up, 0, 70);
    press(HS_DOWN, 80);    pair(116, WPE_KEY_Down, 0, 80);
    wheel(HS_DIGIT_2, 0, 3);
    wheel(HS_DIGIT_8, 0, -3);
    wheel(HS_DIGIT_4, 2, 0);
    wheel(HS_DIGIT_6, -2, 0);
    press(HS_HOLD_8, 85); pair(17, '8', 0, 85);
    assert(!web_keypad_press(&pad, VIEW, HS_BACK, 90));

    web_keypad_reset(&pad, WEB_KEYPAD_NUMBER);
    press(HS_DIGIT_2, 100); pair(11, '2', 0, 100);
    press(HS_DIGIT_4, 101); pair(13, '4', 0, 101);
    press(HS_DIGIT_6, 102); pair(15, '6', 0, 102);
    press(HS_DIGIT_8, 103); pair(17, '8', 0, 103);
    press(HS_DIGIT_0, 110); pair(19, '0', 0, 110);
    press(HS_STAR, 120);    pair(17, '*', WPE_MODIFIER_KEYBOARD_SHIFT, 120);
    press(HS_HASH, 130);    pair(12, '#', WPE_MODIFIER_KEYBOARD_SHIFT, 130);
    press(HS_LEFT, 140);    pair(113, WPE_KEY_Left, 0, 140);
    press(HS_RIGHT, 150);   pair(114, WPE_KEY_Right, 0, 150);
    press(HS_BACK, 160);    pair(22, WPE_KEY_BackSpace, 0, 160);

    web_keypad_reset(&pad, WEB_KEYPAD_TEXT);
    press(HS_UP, 170);      pair(23, WPE_KEY_Tab, WPE_MODIFIER_KEYBOARD_SHIFT, 170);
    press(HS_DOWN, 180);    pair(23, WPE_KEY_Tab, 0, 180);
    press(HS_LEFT, 190);    pair(113, WPE_KEY_Left, 0, 190);
    press(HS_RIGHT, 195);   pair(114, WPE_KEY_Right, 0, 195);
    count = consumed = 0;
    press(HS_DIGIT_4, 200);
    press(HS_DIGIT_4, 300);
    assert(count == consumed && !web_keypad_tick(&pad, VIEW, 799));
    assert(web_keypad_tick(&pad, VIEW, 800));
    pair(43, 'h', 0, 800);
    press(HS_DIGIT_4, 1200);
    press(HS_DIGIT_4, 1300);
    press(HS_DIGIT_4, 1400);
    press(HS_DIGIT_0, 1500); pair(31, 'i', 0, 1500);
    press(HS_HASH, 1600);    pair(65, ' ', 0, 1600);
    press(HS_DIGIT_2, 1700);
    press(HS_OK, 1800);      pair(38, 'A', WPE_MODIFIER_KEYBOARD_SHIFT, 1800);
    pair(36, WPE_KEY_Return, 0, 1800);
    press(HS_DIGIT_7, 1900);
    press(HS_BACK, 2000); // cancel local candidate without deleting page text
    assert(count == consumed && !web_keypad_tick(&pad, VIEW, 3000));
    press(HS_DIGIT_2, 3100);
    press(HS_HOLD_2, 3550); // The digit replaces the letter of its press
    pair(11, '2', 0, 3550);
    press(HS_DIGIT_2, 3600);
    press(HS_DIGIT_2, 3700);
    press(HS_HOLD_2, 4150); // Only that of the last one
    pair(38, 'A', WPE_MODIFIER_KEYBOARD_SHIFT, 4150);
    pair(11, '2', 0, 4150);
    press(HS_HOLD_0, 4200);
    pair(19, '0', 0, 4200);
    assert(!pad.pending && pad.uppercase && !web_keypad_tick(&pad, VIEW, 5100));
    press(HS_STAR, UINT32_MAX - 249);
    assert(!web_keypad_tick(&pad, VIEW, 249));
    assert(web_keypad_tick(&pad, VIEW, 250));
    pair(17, '*', WPE_MODIFIER_KEYBOARD_SHIFT, 250);
    for (int i = 0; i < 4; ++i) press(HS_STAR, 600 + 50 * i);
    assert(web_keypad_tick(&pad, VIEW, 1500));
    pair(21, '+', WPE_MODIFIER_KEYBOARD_SHIFT, 1500);
    for (int i = 0; i < 5; ++i) press(HS_DIGIT_2, 2000 + 50 * i);
    press(HS_DIGIT_2, 2700); // exact deadline starts a fresh character
    pair(38, 'A', WPE_MODIFIER_KEYBOARD_SHIFT, 2700);
    web_keypad_reset(&pad, WEB_KEYPAD_BROWSE);
    assert(!web_keypad_tick(&pad, VIEW, 5000));

    enum handset_key reserved[] = {
        HS_CALL, HS_END, HS_CLOSED, HS_OPENED, HS_POWER, HS_VOLUME_UP, HS_VOLUME_DOWN,
        HS_LEFT_SOFT, HS_RIGHT_SOFT, HS_NONE
    };
    for (unsigned i = 0; i < sizeof reserved / sizeof reserved[0]; ++i) {
        assert(!web_keypad_press(&pad, VIEW, reserved[i], 6000));
        assert(count == consumed);
    }
    web_keypad_reset(&pad, WEB_KEYPAD_TEXT);
    press(HS_DIGIT_2, 7000);
    assert(!web_keypad_press(&pad, VIEW, HS_CLOSED, 7100));
    assert(!web_keypad_tick(&pad, VIEW, 8000));
    web_keypad_reset(&pad, WEB_KEYPAD_TEXT);
    press(HS_DIGIT_3, 9000);
    focused = false;
    assert(!web_keypad_tick(&pad, VIEW, 9750));
    focused = true;
    assert(!web_keypad_tick(&pad, VIEW, 9900));
    mapped = false;
    assert(!web_keypad_press(&pad, VIEW, HS_OK, 10000));
    assert(!web_keypad_press(&pad, NULL, HS_DIGIT_3, 10100));
    assert(count == consumed && !allocated);
    mapped = focused = true;
    web_keypad_reset(&pad, WEB_KEYPAD_TEXT);
    for (int i = 0; i < 6; ++i) press(HS_DIGIT_1, 11000 + 50 * i);
    assert(web_keypad_tick(&pad, VIEW, 12100));
    pair(KEY_SLASH + 8, '/', 0, 12100);
    for (int i = 0; i < 7; ++i) press(HS_DIGIT_1, 13000 + 50 * i);
    assert(web_keypad_tick(&pad, VIEW, 14100));
    pair(KEY_SEMICOLON + 8, ':', WPE_MODIFIER_KEYBOARD_SHIFT, 14100);
    for (int i = 0; i < 8; ++i) press(HS_DIGIT_1, 15000 + 50 * i);
    assert(web_keypad_tick(&pad, VIEW, 16100));
    pair(KEY_MINUS + 8, '_', WPE_MODIFIER_KEYBOARD_SHIFT, 16100);
    assert(count == consumed);
    // Wikipedia trial. All four letters of "moon" share key 6, so three
    // deliberate pauses must commit exactly one pending character each.
    count = consumed = 0;
    web_keypad_reset(&pad, WEB_KEYPAD_TEXT);
    press(HS_DIGIT_6, 17000);
    assert(web_keypad_tick(&pad, VIEW, 17750));
    pair(KEY_M + 8, 'm', 0, 17750);
    for (unsigned start = 18000; start <= 19000; start += 1000) {
        press(HS_DIGIT_6, start);
        press(HS_DIGIT_6, start + 50);
        press(HS_DIGIT_6, start + 100);
        assert(web_keypad_tick(&pad, VIEW, start + 850));
        pair(KEY_O + 8, 'o', 0, start + 850);
    }
    press(HS_DIGIT_6, 20000);
    press(HS_DIGIT_6, 20050);
    press(HS_OK, 20100);
    pair(KEY_N + 8, 'n', 0, 20100);
    pair(KEY_ENTER + 8, WPE_KEY_Return, 0, 20100);
    assert(count == consumed && !web_keypad_tick(&pad, VIEW, 21000));
    puts("OPENFLIP_WPE_KEYPAD_OK");
    return 0;
}
