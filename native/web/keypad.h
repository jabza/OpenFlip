#pragma once
// Turns handset keys and typed text into WPE keyboard events. Which letter a
// key means is the shell's business. Here a digit in a field is a digit.
#include <stdbool.h>
#include <wpe/wpe-platform.h>
#include "../keys.h"

// One zero-initialised state per page, used only on the WPE main thread.
struct web_keypad {
    bool field;      // a text field has the focus
};

// The D-pad and OK as the page would get them from a keyboard. focus.js comes
// first. 2, 4, 6 and 8 scroll. Held 2 and 8 go to the top and the end. True if
// the key has a use here.
bool web_keypad_press(struct web_keypad *state, WPEView *view, enum handset_key key, uint32_t now_ms);
void web_keypad_tab(WPEView *view, bool back, uint32_t now_ms);
// A finger: m moves it to a point in the view, p puts it down, r lifts it and l takes it away. Taps and drags are made of it.
void web_keypad_point(WPEView *view, char what, double x, double y, uint32_t now_ms);
// One tap of a finger at a point in the view.
void web_keypad_tap(WPEView *view, double x, double y, uint32_t now_ms);
// One step of a finger that drags by dx, dy. Count up from 0. False after the last.
bool web_keypad_drag(WPEView *view, double x, double y, double dx, double dy, int step, uint32_t now_ms);
// One notch of a wheel at a point in the view. In zooms a map in, and scrolls up.
void web_keypad_wheel(WPEView *view, double x, double y, bool in, uint32_t now_ms);
// UTF-8 as keystrokes. \b deletes, \n is Return, \x1b is Escape,
// and \x1c and \x1d move the caret.
void web_keypad_type(WPEView *view, const char *text, uint32_t now_ms);
