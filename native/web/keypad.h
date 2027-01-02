#ifndef OPENFLIP_WEB_KEYPAD_H
#define OPENFLIP_WEB_KEYPAD_H

#include <stdbool.h>
#include <wpe/wpe-platform.h>
#include "../handset.h"

enum web_keypad_mode { WEB_KEYPAD_BROWSE, WEB_KEYPAD_NUMBER, WEB_KEYPAD_TEXT };
enum { WEB_KEYPAD_TAP_MS = KEY_TAP_MS };

// One zero-initialised state per view, used only on the WPE main thread.
// Browse: D-pad moves spatial focus. Tap 2/8/4/6 to scroll up/down/left/right.
// Edit: Up/Down move focus, Left/Right move the caret. OK sends Return.
// Number mode types literal digits.
// In text mode # toggles case, * cycles symbols, 0 starts with a space.
struct web_keypad {
    enum web_keypad_mode mode;
    bool uppercase, anchored;
    enum handset_key pending;
    unsigned index;
    uint32_t since_ms;
};

// Reset on field, page, foreground or view changes. Never commit across focus.
// The caller owns the view throughout dispatch and cancels timers on teardown.
void web_keypad_reset(struct web_keypad *state, enum web_keypad_mode mode);
// True means consumed, not confirmation that the web page handled the event.
// In browse mode Back is left to the host's history / return-to-Tools action.
bool web_keypad_press(struct web_keypad *state, WPEView *view, enum handset_key key, uint32_t now_ms);
// While pending != HS_NONE, schedule one call at since_ms + WEB_KEYPAD_TAP_MS.
// Use monotonic milliseconds for both APIs. No busy polling is needed.
bool web_keypad_tick(struct web_keypad *state, WPEView *view, uint32_t now_ms);

#endif
