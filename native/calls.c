#include "calls.h"
#include "app.h"
#include "phone/phone.h"
#include "platform.h"
#include "ui.h"
#include <stdio.h>

static bool ringing;

enum call calls_state(void)
{
    struct phone_call c[PHONE_CALLS];
    if (!phone_calls(c)) return IDLE;
    return c[0].state == CALL_INCOMING || c[0].state == CALL_WAITING ? RINGING : CONNECTED;
}

bool calls_tick(int64_t now)
{
    (void)now;
    struct phone_call c[PHONE_CALLS];
    bool ring = phone_calls(c) && c[0].state == CALL_INCOMING;
    if (ring == ringing) return false;
    ringing = ring;
    if (ring) alert_play(ALERT_RING);
    else alert_stop();
    return true;
}

bool calls_key(enum handset_key key, int64_t now)
{
    (void)now;
    struct phone_call c[PHONE_CALLS];
    if (!phone_calls(c)) return false;
    bool ring = c[0].state == CALL_INCOMING || c[0].state == CALL_WAITING;
    if (key == HS_LEFT_SOFT || key == HS_END || key == HS_POWER) phone_hang_up(c[0].id);
    else if (ring && (key == HS_OK || key == HS_CALL)) phone_answer(c[0].id);
    else return false;
    return true;
}

void calls_draw(bool closed, int64_t now)
{
    (void)now;
    struct phone_call c[PHONE_CALLS];
    bool call = phone_calls(c), ring = calls_state() == RINGING;
    const char *who = !call ? "" : *c[0].name ? c[0].name : *c[0].number ? c[0].number : "Private number";
    ui_empty(UI_ICON_PHONE, who, ring ? "Incoming call" : "In call");
    if (!closed) ui_keys(ring ? "Decline" : "End", ring ? "Answer" : NULL, NULL);
}

int64_t calls_next(int64_t now) { (void)now; return APP_IDLE; }
