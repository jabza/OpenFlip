#ifndef OPENFLIP_HANDSET_H
#define OPENFLIP_HANDSET_H

#include <stdbool.h>
#include <stdint.h>
#include <poll.h>
#include <linux/input-event-codes.h>

/* Both active-low Hall inputs are asserted on closure on nokia-beatles.
 * GPIO36 reports SW_KEYPAD_SLIDE even on devices where GPIO92 stays idle. */
#define HANDSET_LID_MASK ((1UL << SW_LID) | (1UL << SW_KEYPAD_SLIDE))

enum handset_key {
    HS_NONE, HS_UP, HS_DOWN, HS_LEFT, HS_RIGHT, HS_OK, HS_BACK,
    HS_LEFT_SOFT, HS_RIGHT_SOFT, HS_END, HS_CALL, HS_CLOSED, HS_OPENED,
    HS_DIGIT_0, HS_DIGIT_1, HS_DIGIT_2, HS_DIGIT_3, HS_DIGIT_4,
    HS_DIGIT_5, HS_DIGIT_6, HS_DIGIT_7, HS_DIGIT_8, HS_DIGIT_9,
    HS_STAR, HS_HASH, HS_POWER, HS_VOLUME_UP, HS_VOLUME_DOWN,
    HS_HOLD_0, HS_HOLD_1, HS_HOLD_2, HS_HOLD_3, HS_HOLD_4,
    HS_HOLD_5, HS_HOLD_6, HS_HOLD_7, HS_HOLD_8, HS_HOLD_9
};

/* Single-threaded, single-panel interface. Errors from open/draw return -1. */
int handset_open(void);
/* Editors opt into one digit on release or one hold at 500 ms. Changing
 * mode cancels pending input. By default digits fire on press. */
void handset_digit_holds(bool enabled);
enum handset_key handset_poll(int timeout_ms);
/* A readable or disconnected peer wakes the caller with HS_NONE. */
enum handset_key handset_poll_with_fd(int timeout_ms, int peer);
/* Borrow both descriptors for one wait. Keypad and lid events take priority. */
enum handset_key handset_poll_with_peers(int timeout_ms, int web, struct pollfd phone);
/* A complete 240 x 320 RGB565 frame, or NULL to clear the inner screen. */
int handset_draw(const uint16_t *pixels);
void handset_close(void);
int handset_self_test(void);

#endif
