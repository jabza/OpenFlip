// Plays nothing, but takes as long as it would. For the PC build, the tests and the
// simulator, by the clock that they give.
#include "fake.h"
#include "play.h"
#include "text.h"
#include <limits.h>
#include <poll.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
enum { FRAME_MS = 80 };

static const struct { const char *name, *title, *by; int length; } made[] = { // The songs by name
    { "01 First light.mp3", "First light", "The Harbour Band", 204 }, { "02 Salt and rope.mp3", "Salt and rope", "The Harbour Band", 187 },
    { "03 Home before the rain.mp3", "Home before the rain", "The Harbour Band", 251 }, { "Recording 12.m4a", "", "", 742 },
    { "VID_0042.mp4", "", "", 48 }
};
enum { SONGS = 3 };
static struct play_now plays = { .path = "", .title = "", .by = "" };
static char path[MEDIA_PATH];
static int which, side, drawn = -1;
static bool across, halt, hush, others;
static int64_t clock_now, since, base, ready;
static uint16_t pixels[240 * 320];

const struct play_now *play_now(void) { return &plays; }
static bool going(void) { return plays.state == PLAY_ON; }
int64_t play_position(void)
{
    int64_t at = base + (going() ? clock_now - since : 0);
    return plays.length && at > plays.length ? plays.length : at;
}

static void draw(void)
{
    int at = (int)(play_position() / FRAME_MS), w = plays.film ? 240 : side, h = plays.film ? 135 : side;
    if (plays.film ? at == drawn : drawn >= 0) return;
    drawn = at;
    bool lying = plays.film && across;
    if (lying) w = 180, h = 320;
    fake_media_scene(plays.film ? 3 : which + 7, plays.film ? (float)at / 400 : 0, lying, pixels, w, h);
    plays.w = w;
    plays.h = h;
    plays.pixels = pixels;
}

static void start(void)
{
    plays = (struct play_now){ .state = PLAY_OPENING, .path = path, .title = "", .by = "" };
    for (which = 0; which < COUNT(made) && strcmp(strrchr(path, '/') + 1, made[which].name);) ++which;
    base = 0;
    drawn = -1;
    ready = clock_now + fake_media_delay;
}

static void hold(void)
{
    if (!going() && plays.state != PLAY_PAUSED) return;
    base = play_position();
    since = clock_now;
    plays.state = halt || hush ? PLAY_PAUSED : PLAY_ON;
}

void play_open(const char *file, bool with_others, int cover)
{
    COPY(path, file);
    others = with_others;
    side = cover;
    halt = false;
    start();
}
void play_close(void) { plays = (struct play_now){ .path = "", .title = "", .by = "" }; }
void play_pause(bool pause)
{
    halt = pause;
    if (!pause && plays.state == PLAY_OVER) play_go(0);
    hold();
}
void play_hush(bool on)
{
    if (hush != on) hush = on, hold();
}
void play_go(int64_t ms)
{
    if (plays.state == PLAY_OVER) plays.state = PLAY_PAUSED;
    if (!going() && plays.state != PLAY_PAUSED) return;
    base = ms < 0 ? 0 : ms > plays.length ? plays.length : ms;
    since = clock_now;
    hold();
}
bool play_next(int way)
{
    if (!others || which >= SONGS || which + way < 0 || which + way >= SONGS) return false;
    strcpy(strrchr(path, '/') + 1, made[which + way].name);
    start();
    return true;
}
void play_fit(int height, bool lying) { (void)height; across = lying; drawn = -1; }
bool play_busy(void) { return going() || plays.state == PLAY_OPENING; }

bool play_update(int64_t now, bool dark)
{
    clock_now = now;
    if (plays.state == PLAY_OPENING && now >= ready) {
        bool known = which < COUNT(made) && fake_media_state == MEDIA_SHOWN;
        plays.state = known ? PLAY_ON : PLAY_FAILED;
        plays.trouble = known ? MEDIA_SHOWN : fake_media_state == MEDIA_SHOWN ? MEDIA_UNREADABLE : fake_media_state;
        if (!known) return true;
        since = now;
        static char stem[80];
        text_copy(stem, (size_t)media_stem(made[which].name) + 1, made[which].name);
        plays.title = *made[which].title ? made[which].title : stem;
        plays.by = made[which].by;
        plays.length = made[which].length * 1000LL;
        plays.sound = true;
        plays.film = plays.wide = which == COUNT(made) - 1;
        plays.song = others && which < SONGS;
        plays.place = which;
        plays.count = others && which < SONGS ? SONGS : 1;
        if (plays.film || which < SONGS - 1) draw(); // One has no cover
        hold();
        return true;
    }
    if (dark && plays.film && going()) play_pause(true);
    int last = drawn;
    if (plays.film && plays.state != PLAY_FAILED) draw();
    if (going() && play_position() >= plays.length) {
        if (play_next(1)) return true;
        base = plays.length;
        plays.state = PLAY_OVER;
        return true;
    }
    return drawn != last;
}

int play_wait(struct pollfd *peer, int timeout, int64_t now)
{
    *peer = (struct pollfd){ .fd = -1 };
    int64_t left = plays.state == PLAY_OPENING ? ready - now : !going() ? INT_MAX : plays.film ? FRAME_MS - play_position() % FRAME_MS : plays.length - play_position();
    if (left == INT_MAX) return timeout;
    if (left < 0) left = 0;
    return timeout < 0 || left < timeout ? (int)left : timeout;
}
