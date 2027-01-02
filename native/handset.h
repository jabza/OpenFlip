#ifndef OPENFLIP_HANDSET_H
#define OPENFLIP_HANDSET_H

#include <stdbool.h>
#include <stdint.h>
#include <poll.h>
#include <linux/input-event-codes.h>
#include "keys.h"

/* Both active-low Hall inputs are asserted on closure on nokia-beatles.
 * GPIO36 reports SW_KEYPAD_SLIDE even on devices where GPIO92 stays idle. */
#define HANDSET_LID_MASK ((1UL << SW_LID) | (1UL << SW_KEYPAD_SLIDE))

/* Single-threaded, single-panel interface. Errors from open/draw return -1. */
int handset_open(void);
/* A digit fires on its press. With holds, one that stays down also gives
 * HS_HOLD_n after KEY_HOLD_MS. Changing the mode cancels a hold under way. */
void handset_digit_holds(bool enabled);
/* When the key that was returned last went down, on CLOCK_MONOTONIC. A slow
 * redraw may lie between the press and the call that returns it. */
int64_t handset_key_ms(void);
bool handset_key_again(void); // An arrow or volume key that is held comes again and again
unsigned handset_presses(void); // How many there were. What comes again is still the same one
enum handset_key handset_poll(int timeout_ms);
/* A readable or disconnected peer wakes the caller with HS_NONE. */
enum handset_key handset_poll_with_fd(int timeout_ms, int peer);
/* Borrow the browser's descriptor and those of the services for one wait.
 * Keypad and lid events take priority. */
enum { HANDSET_SERVICES = 11 };
enum handset_key handset_poll_with_peers(int timeout_ms, int web, const struct pollfd *services, int count);
/* A complete 240 x 320 RGB565 frame, or NULL to clear the inner screen. */
int handset_draw(const uint16_t *pixels);
/* Black, and the panel and its light off. The key light and sleep follow
 * that. The next handset_draw() lights it again, also one of NULL, which the
 * cover needs: both panels share one light and the inner one has to run. */
int handset_off(void);
void handset_close(void);
int handset_self_test(void);

#endif
