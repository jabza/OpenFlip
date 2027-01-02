#include "calls.h"
#include "app.h"
#include "big.h"
#include "hardware.h"
#include "lang.h"
#include "talk/talk.h"
#include "phone/phone.h"
#include "platform.h"
#include "settings.h"
#include "sim.h"
#include "text.h"
#include "ui.h"
#include "when.h"
#include <stdio.h>
#include <string.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
enum { GRACE_MS = 500, SAME_PRESS_MS = 400, NOTE_MS = 4000, VOLUME_MS = 2000, OTHER_H = 37, SIGNS_H = 24, CALLS = PHONE_CALLS + 1 };
#define OVER_TALK (1U << 31)    // Marks the ids of its calls

static unsigned asking;         // The call that waits for an answer
static int64_t asked_at, ended_at;
static unsigned silenced;       // Its ringing was stopped with a volume key
static enum alert sounding;
static struct { unsigned call; char keys[15]; } tones; // Sent in this call
static struct { unsigned call; int seconds; } over;    // How long it was
static struct { int level; int64_t until; } volume;    // Shown since a volume key

static bool asks(const struct phone_call *c) { return c->state == CALL_INCOMING || c->state == CALL_WAITING; }
static bool up(const struct phone_call *c) { return !asks(c) && c->state != CALL_ENDED; }
// Somebody rings while another call goes on.
static bool second(const struct phone_call *c, int n) { return n > 1 && asks(c) && up(c + 1); }

static bool chats(const struct phone_call *c) { return c->id & OVER_TALK; }

// Calls of the phone network and the one over Signal or Telegram, as one list in the order of
// phone_calls(). Only one of both kinds can be talked on.
static int all_calls(struct phone_call c[CALLS])
{
    static const enum call_state states[] = {
        [TALK_CALLING] = CALL_DIALLING, [TALK_RINGS_THERE] = CALL_ALERTING, [TALK_RINGS] = CALL_INCOMING, [TALK_JOINS] = CALL_ACTIVE,
        [TALK_TALKS] = CALL_ACTIVE, [TALK_LOST_TOUCH] = CALL_ACTIVE, [TALK_OVER] = CALL_ENDED
    };
    static const enum call_end ends[] = {
        [TALK_HUNG_UP] = CALL_END_NORMAL, [TALK_WAS_BUSY] = CALL_END_BUSY, [TALK_DECLINED] = CALL_END_REFUSED, [TALK_UNANSWERED] = CALL_END_NORMAL,
        [TALK_NOT_ALLOWED] = CALL_END_REFUSED, [TALK_CALL_FAILED] = CALL_END_ERROR
    };
    struct talk_call f;
    int n = phone_calls(c);
    if (!talk_call(&f)) return n;
    struct phone_call own = { .id = f.id | OVER_TALK, .state = states[f.state], .end = ends[f.end], .since = f.since };
    COPY(own.name, f.name);
    COPY(own.number, f.number);
    if (own.state == CALL_INCOMING && n && c->state != CALL_ENDED) own.state = CALL_WAITING;
    // What needs an answer comes first, and what has ended last.
    int at = n && (asks(c) || (own.state == CALL_ENDED && c->state != CALL_ENDED)) ? n : 0;
    memmove(c + at + 1, c + at, (size_t)(n - at) * sizeof *c);
    c[at] = own;
    return n + 1;
}

static struct talk_call chat_call_now(void)
{
    struct talk_call f = {0};
    talk_call(&f);
    return f;
}
static struct phone_audio audio_of(const struct phone_call *c)
{
    if (!chats(c)) return phone_audio();
    struct talk_call f = chat_call_now();
    bool head = os_hardware.call_audio == 1 && os_hardware.route == DEVICE_HEADSET;
    return (struct phone_audio){ head ? ROUTE_HEADSET : f.route, f.muted };
}

// Leads the sound of a call over the internet to the ear or the loudspeaker. The phone's
// service does that for its own calls. While it rings here, the ring tone has the loudspeaker.
static void lead_sound(int64_t now)
{
    static int led = DEVICE_UNKNOWN;
    static int64_t since;
    struct talk_call f;
    bool talks = talk_call(&f) && f.state != TALK_RINGS && f.state != TALK_OVER;
    int to = !talks ? DEVICE_UNKNOWN : f.route == ROUTE_SPEAKER ? DEVICE_SPEAKER : DEVICE_EARPIECE;
    // The device service began anew, or the phone network had the sound meanwhile.
    bool lost = talks && os_hardware.call_audio == 0 && now > since + 2000;
    if ((to == led && !lost) || !os_hardware.connected || !device_chat_audio(os_device, to)) return;
    led = to;
    since = now;
}
static void hang_up(const struct phone_call *c) { if (chats(c)) talk_hang_up(); else phone_hang_up(c->id); }
// The phone network can hold a call for another one of its own, but not for those.
static void answer(const struct phone_call *c, int n)
{
    for (int i = 1; i < n; ++i) if (up(&c[i]) && chats(&c[i]) != chats(c)) hang_up(&c[i]);
    if (chats(c)) talk_pick_up();
    else phone_answer(c->id);
}

enum call calls_state(void)
{
    struct phone_call c[CALLS];
    return !all_calls(c) ? IDLE : asks(c) ? RINGING : CONNECTED;
}

bool calls_tick(int64_t now)
{
    struct phone_call c[CALLS];
    int n = all_calls(c);
    unsigned id = n && asks(c) ? c->id : 0;
    enum alert sound = !id || id == silenced ? ALERT_NONE : second(c, n) ? ALERT_WAITING : ALERT_RING;
    bool changed = id != asking || sound != sounding;
    if (id != asking) asked_at = now;
    asking = id;
    if (sound != sounding) {
        alert_stop();
        if (sound) alert_play(sound);
    }
    sounding = sound;
    lead_sound(now);
    if (n && c->state == CALL_ENDED && over.call != c->id) {
        over.call = c->id;
        over.seconds = c->since ? (int)((now - c->since) / 1000) : 0;
    }
    return changed;
}

// --- Keys --------------------------------------------------------------------

static bool lid_closed(const struct phone_call *c, int n)
{
    // At the ear or not at all. With any other sound the call can go on.
    if (audio_of(c).route != ROUTE_EARPIECE) return false;
    for (int i = 0; i < n; ++i) if (up(&c[i])) hang_up(&c[i]);
    return true;
}

static bool send_tone(const struct phone_call *c, char key)
{
    size_t n = strlen(tones.keys);
    if (tones.call != c->id) n = 0;
    else if (n == sizeof tones.keys - 1) memmove(tones.keys, tones.keys + 1, n--);
    tones.call = c->id;
    tones.keys[n] = key;
    tones.keys[n + 1] = 0;
    phone_tone(key);
    return true;
}

static bool answer_key(const struct phone_call *c, int n, enum handset_key key, int64_t now)
{
    if (key == HS_VOLUME_UP || key == HS_VOLUME_DOWN) {
        silenced = c->id;
        return true;
    }
    // This key was meant for the page that the call has just covered.
    if (now < asked_at + GRACE_MS) return false;
    if (key == HS_OK || key == HS_CALL) answer(c, n);
    else if (key == HS_LEFT_SOFT || key == HS_END) hang_up(c);
    else return false;
    return true;
}

// Each press counts, as the phone is at the ear and not looked at. It never gets
// silent. The service says what it set a little later than keys can be pressed.
static bool volume_key(enum handset_key key, int64_t now)
{
    int level = now < volume.until ? volume.level : os_hardware.volume[DEVICE_CALL];
    if (level < 0) return false;
    level += key == HS_VOLUME_UP ? 10 : -10;
    volume.level = level < 10 ? 10 : level > 100 ? 100 : level;
    volume.until = now + VOLUME_MS;
    device_volume(os_device, DEVICE_CALL, volume.level);
    return true;
}

bool calls_key(enum handset_key key, int64_t now)
{
    struct phone_call c[CALLS];
    int n = all_calls(c);
    if (!n) return false;
    if (key == HS_CLOSED) return lid_closed(c, n);
    if (key == HS_END || key == HS_POWER) {
        // Both can report one press. It must not end two calls.
        if (now >= ended_at && now < ended_at + SAME_PRESS_MS) return false;
        key = HS_END;
    }
    bool used = true, talking = c->state == CALL_ACTIVE, other = n > 1 && c[1].state == CALL_HELD;
    if (asks(c)) used = answer_key(c, n, key, now);
    else if (c->state == CALL_ENDED) return false;
    else if (key == HS_VOLUME_UP || key == HS_VOLUME_DOWN) return volume_key(key, now);
    else if (key == HS_END) hang_up(c);
    else if (c->state == CALL_HELD && (key == HS_OK || key == HS_CALL)) phone_swap();
    else if (c->state == CALL_HELD) return false;
    else if (chats(c)) {
        struct talk_call f = chat_call_now();
        if (key == HS_OK) talk_speaker(f.route != ROUTE_SPEAKER);
        else if (key == HS_LEFT_SOFT) talk_mute(!f.muted);
        else if (key == HS_RIGHT_SOFT) talk_call_camera(!f.camera);
        else return false;
    } else if (key == HS_OK) phone_speaker(phone_audio().route != ROUTE_SPEAKER);
    else if (!talking) return false;
    else if (key == HS_LEFT_SOFT) phone_mute(!phone_audio().muted);
    else if (other && (key == HS_CALL || key == HS_RIGHT_SOFT)) phone_swap();
    else if (key == HS_STAR || key == HS_HASH) send_tone(c, key == HS_STAR ? '*' : '#');
    else if (key >= HS_DIGIT_0 && key <= HS_DIGIT_9) send_tone(c, (char)('0' + key - HS_DIGIT_0));
    else return false;
    if (used && key == HS_END) ended_at = now;
    return used;
}

// --- Drawing -----------------------------------------------------------------

static const char *who(const struct phone_call *c)
{
    return *c->name ? c->name : *c->number ? calls_number(c->number) : T("Private number");
}

// What is going on with it. Short enough for the line about the other call.
static const char *state(const struct phone_call *c, int64_t now)
{
    static char out[64];
    static const char *const ends[] = {
        [CALL_END_BUSY] = N_("Busy"), [CALL_END_REFUSED] = N_("Declined"), [CALL_END_NO_SERVICE] = N_("No service"),
        [CALL_END_ERROR] = N_("Call failed")
    };
    switch (c->state) {
    case CALL_DIALLING: return T("Calling");
    case CALL_ALERTING: return T("Ringing");
    case CALL_INCOMING: case CALL_WAITING:
        if (!chats(c)) return T("Incoming call");
        return chat_call_now().video ? T("Incoming video call") : T("Incoming call");
    case CALL_HELD: return T("On hold");
    case CALL_ACTIVE:
        if (chats(c) && chat_call_now().state != TALK_TALKS) return chat_call_now().state == TALK_JOINS ? T("Connecting") : T("Connecting again");
        when_length(out, sizeof out, (int)((now - c->since) / 1000)); return out;
    case CALL_ENDED: break;
    }
    if (chats(c) && chat_call_now().end == TALK_UNANSWERED) return T("No answer");
    if (chats(c) && chat_call_now().end == TALK_NOT_ALLOWED) return T("Takes calls from contacts only");
    if (c->end != CALL_END_NORMAL) return T(ends[c->end]);
    int n = snprintf(out, sizeof out, "%s", T("Call ended"));
    if (c->since && over.call == c->id) {
        out[n++] = ' ';
        when_length(out + n, (int)sizeof out - n, over.seconds);
    }
    return out;
}

static void draw_other(const struct phone_call *c, bool named, int64_t now)
{
    const char *tag = c->state == CALL_ENDED ? T("Ended") : state(c, now);
    int w = ui_width(UI_SMALL, tag), y = UI_TOP + (OTHER_H - ui_height(UI_SMALL))/2;
    ui_text(UI_PAD, y, UI_W - 2*UI_PAD - w - 8, UI_LEFT, UI_SMALL, UI_INK, named ? who(c) : T("Other call"));
    ui_text(UI_W - UI_PAD - w, y, w + 1, UI_RIGHT, UI_SMALL, UI_MUTED, tag);
    ui_fill(0, UI_TOP + OTHER_H - 1, UI_W, 1, UI_LINE);
}

// What differs from a plain call at the ear, in one centred line.
static void draw_signs(const struct phone_call *c, int y)
{
    struct phone_audio audio = audio_of(c);
    const struct { bool on; enum ui_icon icon; const char *text; enum ui_tone tone; } signs[] = {
        { asks(c) && silenced == c->id, UI_ICON_BELL_OFF, T("Silenced"), UI_MUTED },
        { up(c) && audio.muted, UI_ICON_MIC_OFF, T("Muted"), UI_ALERT },
        { up(c) && chats(c) && chat_call_now().their_mute, UI_ICON_MIC_OFF, T("They are muted"), UI_MUTED },
        { up(c) && audio.route == ROUTE_SPEAKER, UI_ICON_VOLUME, T("Speaker"), UI_ACCENT },
        { up(c) && audio.route == ROUTE_HEADSET, UI_ICON_HEADSET, T("Headset"), UI_ACCENT },
        { up(c) && audio.route == ROUTE_BLUETOOTH, UI_ICON_BLUETOOTH, T("Bluetooth"), UI_ACCENT },
    };
    int total = -16;
    for (int i = 0; i < COUNT(signs); ++i) if (signs[i].on) total += 30 + ui_width(UI_SMALL, signs[i].text) + 16;
    int x = (UI_W - total)/2;
    for (int i = 0; i < COUNT(signs); ++i) {
        if (!signs[i].on) continue;
        int w = ui_width(UI_SMALL, signs[i].text);
        ui_icon(x, y, UI_M, signs[i].icon, signs[i].tone);
        ui_text(x + 30, y + (SIGNS_H - ui_height(UI_SMALL))/2, w + 1, UI_LEFT, UI_SMALL, UI_INK, signs[i].text);
        x += 30 + w + 16;
    }
}

static void draw_volume(int y)
{
    int x = UI_W/6;
    ui_icon(x, y, UI_M, UI_ICON_VOLUME, UI_ACCENT);
    ui_bar(x + 32, y + (SIGNS_H - 12)/2, UI_W - 2*x - 32, 12, volume.level, 100);
}

static void draw_keys(const struct phone_call *c, int n)
{
    bool talking = c->state == CALL_ACTIVE, other = n > 1 && c[1].state == CALL_HELD;
    bool over_talk = chats(c);
    struct talk_call f = chat_call_now();
    const char *ear = audio_of(c).route == ROUTE_SPEAKER ? "Earpiece" : "Speaker";
    if (c->state == CALL_ENDED) ui_keys(NULL, NULL, NULL);
    else if (asks(c)) ui_keys("Decline", "Answer", NULL);
    else if (over_talk) ui_keys(f.muted ? "Unmute" : "Mute", ear, f.camera ? "Hide me" : "Camera|call");
    else if (c->state == CALL_HELD) ui_keys(NULL, "Resume", NULL);
    else ui_keys(!talking ? NULL : phone_audio().muted ? "Unmute" : "Mute",
                 ear, talking && other ? "Swap" : NULL);
}

// Their picture fills the screen, and the own one lies small in its corner.
static bool draw_video(const struct phone_call *c, int n, int64_t now)
{
    char title[TALK_NAME + 16], first[TALK_NAME];
    int w, h, own_w, own_h;
    const uint16_t *them = talk_call_view(false, &w, &h), *me = talk_call_view(true, &own_w, &own_h);
    if (!them) return false;
    COPY(first, who(c));
    char *space = strchr(first, ' ');
    if (space && *c->name) *space = 0;
    snprintf(title, sizeof title, "%s %s", first, state(c, now));
    ui_full(w, h, them, true);
    ui_title(title);
    if (me) {
        ui_image(UI_W - own_w - 8, UI_TOP + 8, own_w, own_h, me);
        ui_box(UI_W - own_w - 9, UI_TOP + 7, own_w + 2, own_h + 2, UI_LINE);
    }
    if (audio_of(c).muted) ui_icon(8, UI_TOP + 8, UI_M, UI_ICON_MIC_OFF, UI_ALERT);
    if (now < volume.until) {
        ui_fill(0, UI_BOTTOM - SIGNS_H - 16, UI_W, SIGNS_H + 16, UI_BG);
        draw_volume(UI_BOTTOM - SIGNS_H - 8);
    }
    draw_keys(c, n);
    return true;
}

void calls_draw(bool closed, int64_t now)
{
    struct phone_call c[CALLS];
    int n = all_calls(c), bottom = closed ? UI_COVER_H : UI_BOTTOM;
    if (!n) return;
    bool named = !closed || setting(SET_cover_names), failed = c->state == CALL_ENDED && c->end != CALL_END_NORMAL;
    if (!closed && chats(c) && c->state == CALL_ACTIVE && draw_video(c, n, now)) return;
    int own_w, own_h;
    const uint16_t *me = !closed && chats(c) && up(c) ? talk_call_view(true, &own_w, &own_h) : NULL;
    if (n > 1) draw_other(&c[1], named, now);
    else if (me) ui_image((UI_W - own_w)/2, 40, own_w, own_h, me);
    else ui_icon((UI_W - 36)/2, closed ? 36 : 52, UI_L, chats(c) && chat_call_now().video ? UI_ICON_VIDEO : UI_ICON_PHONE, failed ? UI_ALERT : UI_ACCENT);
    int y = closed ? 80 : 108;
    y = ui_text(0, y, UI_W, UI_CENTRE, UI_SMALL, failed ? UI_ALERT : UI_ACCENT, state(c, now));
    if (named) {
        y = big_para(y + 8, UI_INK, who(c));
        // The keys that were sent matter more than the number, once there are any.
        if (!closed && c->state == CALL_ACTIVE && tones.call == c->id) big_para(y + 8, UI_ACCENT, tones.keys);
        else if (chats(c)) ui_text(UI_PAD, y + 8, UI_W - 2*UI_PAD, UI_CENTRE, UI_SMALL, UI_MUTED, chat_call_now().net == TALK_SIGNAL ? "Signal" : "Telegram");
        else if (*c->name) ui_text(UI_PAD, y + 8, UI_W - 2*UI_PAD, UI_CENTRE, UI_SMALL, UI_MUTED, calls_number(c->number));
    }
    if (second(c, n) && chats(c) != chats(c + 1) && !closed)
        ui_para(UI_PAD, bottom - 2*ui_height(UI_SMALL) - 10, UI_W - 2*UI_PAD, UI_CENTRE, UI_SMALL, UI_MUTED, T("Answering ends the other call."));
    else if (up(c) && now < volume.until) draw_volume(bottom - SIGNS_H - 8);
    else draw_signs(c, bottom - SIGNS_H - 8);
    if (!closed) draw_keys(c, n);
}

int64_t calls_next(int64_t now)
{
    struct phone_call c[CALLS];
    int64_t next = now < volume.until ? volume.until : APP_IDLE;
    for (int i = all_calls(c); i--;) {
        int64_t second = c[i].since + ((now - c[i].since) / 1000 + 1) * 1000;
        if (c[i].state == CALL_ACTIVE && second < next) next = second;
    }
    return next;
}

// --- Starting one ------------------------------------------------------------

static const char *note;
static int64_t note_until;

const struct call_trouble *calls_trouble(void)
{
    static const struct call_trouble
        starting = { N_("Not ready yet"), N_("Calls aren't ready yet. Try again in a moment.") },
        flight = { N_("Flight mode is on"), N_("Flight mode is on. Turn it off in Settings.") },
        empty = { N_("No SIM card"), N_("No SIM card. Only emergency calls work.") },
        locked = { N_("SIM locked"), N_("The SIM is locked. Only emergency calls work.") },
        refused = { N_("No service"), N_("The network refuses this SIM. Ask your provider.") },
        nowhere = { N_("No service"), N_("No service here. Only emergency calls may work.") };
    struct phone_status s;
    phone_status(&s);
    if (!s.known) return &starting;
    if (!s.radio) return &flight;
    if (s.sim == PHONE_SIM_ABSENT) return &empty;
    if (s.sim == PHONE_SIM_LOCKED || s.sim == PHONE_SIM_BLOCKED) return &locked;
    if (s.modem != PHONE_MODEM_ENABLED) return &starting;
    if (s.registration == 3) return &refused;
    // Home and roaming. 9 and 10 are the same on a network that prefers data.
    return s.registration == 1 || s.registration == 5 || s.registration == 9 || s.registration == 10 ? NULL : &nowhere;
}

const char *calls_number(const char *number)
{
    static char out[8][PHONE_NUMBER];
    static int turn;
    struct phone_status s;
    phone_status(&s);
    turn = (turn + 1) % COUNT(out);
    phone_spaced(number, s.country < 0 || s.country == 234 || s.country == 235, out[turn]);
    return out[turn];
}

static const char *obstacle(const char *number)
{
    char clean[PHONE_NUMBER];
    size_t n = strlen(number);
    if (!n) return N_("This call came without a number.");
    if (number[n - 1] == '#') return N_("Codes that end in # don't work yet.");
    if (!phone_dialable(number, clean)) return N_("This can't be called. It isn't a phone number.");
    const struct call_trouble *trouble = phone_emergency(clean) ? NULL : calls_trouble();
    if (trouble) {
        sim_ask(); // If that is all it takes
        return trouble->advice;
    }
    return phone_dial(clean) ? NULL : N_("The call didn't start. Try again.");
}

bool calls_dial(const char *number, int64_t now)
{
    note = obstacle(number);
    note_until = note ? now + NOTE_MS : 0;
    return !note;
}

void calls_chat(int64_t chat, bool video, int64_t now)
{
    struct talk_chat c;
    if (!talk_chat(chat, &c) || !c.callable) return;
    if (c.net == TALK_SMS) calls_dial(c.number, now);
    else talk_dial(chat, video);
}

bool calls_note_clear(void)
{
    bool was = note_until != 0;
    note_until = 0;
    return was;
}
void calls_note(int64_t now) { if (now < note_until) ui_note(note); }
int64_t calls_note_due(int64_t now) { return now < note_until ? note_until : APP_IDLE; }
