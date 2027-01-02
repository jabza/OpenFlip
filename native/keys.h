// Physical keys and lid events. No device access, so screens can build anywhere.
#pragma once

enum handset_key {
    HS_NONE, HS_UP, HS_DOWN, HS_LEFT, HS_RIGHT, HS_OK, HS_BACK,
    HS_LEFT_SOFT, HS_RIGHT_SOFT, HS_END, HS_CALL, HS_CLOSED, HS_OPENED,
    HS_DIGIT_0, HS_DIGIT_1, HS_DIGIT_2, HS_DIGIT_3, HS_DIGIT_4,
    HS_DIGIT_5, HS_DIGIT_6, HS_DIGIT_7, HS_DIGIT_8, HS_DIGIT_9,
    HS_STAR, HS_HASH,
    HS_POWER,   // HS_END held
    HS_VOLUME_UP, HS_VOLUME_DOWN,
    HS_HOLD_0, HS_HOLD_1, HS_HOLD_2, HS_HOLD_3, HS_HOLD_4,
    HS_HOLD_5, HS_HOLD_6, HS_HOLD_7, HS_HOLD_8, HS_HOLD_9,
    HS_TORCH,   // HS_SIDE held, with the lid open or closed
    HS_SIDE,    // The button on the side, Nokia's SOS key
    HS_TAP,     // HS_SIDE let go before that, with no other key in between
    HS_MESSAGES, // The key with an envelope
    HS_MEDIA    // The button on a headset's cable
};

// A digit acts when it's pressed. Held in a text field, HS_HOLD_n follows and
// takes the place of what the press wrote. The next press of the same key
// within KEY_TAP_MS gives its next letter.
enum { KEY_TAP_MS = 500, KEY_HOLD_MS = 450 };
