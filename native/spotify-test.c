// The Spotify tool over the made-up account of spotify/fake.c: lists, a search, what
// plays, the setup, and how calls, messages and the closed lid get along with music.
#include "test.h"
#include "app.h"
#include "media/fake.h"
#include "phone/fake.h"
#include "settings.h"
#include "spotify/fake.h"
#include "ui.h"
#include <stdlib.h>
#include <string.h>

static int64_t later(struct phone *s, int64_t now, int ms)
{
    for (int i = 0; i < ms; i += 100) {
        os_draw(s, now);
        os_next(s, now);
        now = wait_ms(s, now, 100);
    }
    return now;
}
static int64_t go(struct phone *s, const char *keys, int64_t now)
{
    for (char one[2] = ""; (*one = *keys++);) {
        press(s, one, now);
        now = later(s, now, 600);
    }
    return now;
}
static int64_t start(struct phone *s, int64_t now)
{
    os_leave_apps(s);
    s->page = HOME;
    CHECK(os_open(s, tool_find("spotify"), now));
    return later(s, now, 300);
}
static bool plays(const char *name) { return spotify_now()->state == SPOTIFY_PLAYS && !strcmp(spotify_now()->item.name, name); }

static int64_t lists(struct phone *s, int64_t now)
{
    struct spotify_item item;
    fake_spotify_start();
    now = start(s, now);
    frame(s, "spotify", now);
    // Liked songs, from the third on
    now = go(s, "do", now);
    frame(s, "spotify-liked", now);
    CHECK(spotify_count(SPOTIFY_LIKED) == 214 && spotify_row(SPOTIFY_LIKED, 2, &item));
    now = go(s, "dddo", now);
    frame(s, "spotify-plays", now);
    CHECK(plays(item.name) && spotify_position(now) > 0);
    now = go(s, "r", now);
    CHECK(spotify_row(SPOTIFY_LIKED, 3, &item) && plays(item.name));
    int was = setting(SET_media_volume);
    setting_set(SET_media_volume, 50);
    os_key(s, HS_UP, now);
    CHECK(setting(SET_media_volume) == 50); // The phone has keys for it
    CHECK(os_key(s, HS_VOLUME_UP, now) && os_key(s, HS_VOLUME_UP, now) && setting(SET_media_volume) == 60);
    setting_set(SET_media_volume, was);
    now = go(s, "o", now);
    frame(s, "spotify-paused", now);
    CHECK(spotify_now()->state == SPOTIFY_PAUSED);
    now = go(s, "o", now);
    CHECK(spotify_now()->state == SPOTIFY_PLAYS);
    // What comes next, and a song goes among it
    now = go(s, ">o", now);
    frame(s, "spotify-next", now);
    now = go(s, "b", now);
    now = go(s, "d>o", now);
    CHECK(*fake_spotify_queued());
    // The strip with what plays is first at home. A playlist of somebody else shows nothing.
    now = go(s, "b", now);
    frame(s, "spotify-home-plays", now);
    now = go(s, "do", now);
    frame(s, "spotify-playlists", now);
    now = go(s, "uuo", now);
    frame(s, "spotify-closed", now);
    now = go(s, "o", now);
    CHECK(spotify_now()->state == SPOTIFY_PLAYS);
    // One's own playlist isn't offered for removal: that would delete it.
    now = start(s, now);
    now = go(s, "bo", now);
    return now;
}

// Three hours of a podcast
static int64_t seeking(struct phone *s, int64_t now)
{
    struct spotify_item long_one = { .uri = "spotify:episode:long", .name = "All of it", .by = "The Long Show", .kind = SPOTIFY_EPISODE, .length = 10800 };
    fake_spotify_start();
    now = start(s, now);
    spotify_play(NULL, &long_one, 0);
    now = later(s, now, 1500);
    now = start(s, now);
    CHECK(plays("All of it"));
#define NEAR(ms) (llabs(spotify_position(now) - (ms)) < 2500)
    now = go(s, "0rr", now);
    CHECK(NEAR(30000));
    now = go(s, "rrrrrrl", now); // However often it's pressed, each is 15 seconds
    CHECK(NEAR(30000 + 5 * 15000 + 3600));
    now = go(s, "5", now);
    CHECK(NEAR(5400000));
    frame(s, "spotify-podcast", now);
    // Held, it begins slowly. A quarter of a minute is enough for all of it, and it stops before the end.
    now = go(s, "0", now);
    int64_t from = now;
    now = hold_ms(s, HS_RIGHT, 1000, now);
    CHECK(spotify_position(now) > 60000 && spotify_position(now) < 200000);
    now = go(s, "0", now);
    from = now;
    now = hold_ms(s, HS_RIGHT, 17000, now);
    CHECK(now - from < 18000 && NEAR(10800000 - 5000) && plays("All of it"));
    now = hold_ms(s, HS_LEFT, 17000, now);
    CHECK(NEAR(0));
    // Only what is held since a press in the player counts, not one that opened it or lit the screen.
    now = hold_ms(s, HS_RIGHT, 300, now);
    now = go(s, "0b", now);
    now = hold_ms(s, HS_RIGHT, 700, now);
    CHECK(plays("All of it") && spotify_position(now) < 4000);
    ++os_press;
    os_again = true;
    for (int i = 0; i < 20; ++i) CHECK(!os_key(s, HS_RIGHT, now += 33));
    os_again = false;
    CHECK(spotify_position(now) < 5000);

    // A song: a press goes to the next one, twice is two, and held it moves the time as well.
    struct spotify_item item;
    spotify_row(SPOTIFY_LIKED, 3, &item);
    spotify_play(SPOTIFY_LIKED, NULL, 2);
    now = later(s, now, 1500);
    now = start(s, now);
    now = hold_ms(s, HS_RIGHT, 2000, now);
    CHECK(spotify_row(SPOTIFY_LIKED, 2, &item) && plays(item.name) && spotify_position(now) > 12000 && spotify_position(now) < 60000);
    now = hold_ms(s, HS_RIGHT, 17000, now);
    CHECK(plays(item.name) && spotify_position(now) > item.length * 1000LL - 7000);
    now = go(s, "0", now);
    press(s, "r", now);
    press(s, "r", now += 200);
    now = later(s, now, 600);
    CHECK(spotify_row(SPOTIFY_LIKED, 4, &item) && plays(item.name));
    press(s, "r", now);
    press(s, "b", now += 100); // Who leaves at once still gets the next one
    now = later(s, now, 300);
    CHECK(spotify_row(SPOTIFY_LIKED, 5, &item) && plays(item.name));
#undef NEAR
    return now;
}

static int64_t searching(struct phone *s, int64_t now)
{
    fake_spotify_start();
    now = start(s, now);
    now = go(s, "o22o", now);
    frame(s, "spotify-found", now);
    now = go(s, "uo", now);
    frame(s, "spotify-found-shows", now);
    now = go(s, "bb", now);
    frame(s, "spotify-words", now);
    // No connection, and once more when there is one
    fake_spotify_trouble(SPOTIFY_OFFLINE);
    now = start(s, now);
    now = go(s, "ddddo", now);
    frame(s, "spotify-offline", now);
    CHECK(spotify_list_trouble(SPOTIFY_RECENT) || spotify_list_trouble(SPOTIFY_SHOWS) || spotify_list_trouble(SPOTIFY_ALBUMS));
    fake_spotify_trouble(SPOTIFY_FINE);
    now = go(s, "o", now);
    frame(s, "spotify-online", now);
    return now;
}

// Music makes room for everything else, and goes on by itself only if it played.
static int64_t others(struct phone *s, int64_t now)
{
    fake_spotify_start();
    now = start(s, now);
    now = go(s, "dodo", now);
    CHECK(spotify_now()->state == SPOTIFY_PLAYS);
    os_leave_apps(s);
    s->page = HOME;
    now = later(s, now, 500);
    frame(s, "spotify-on-home", now);
    // What plays is the lowest line, in every theme and outside too.
    static const char *const themes[] = { "spotify-theme-0", "spotify-theme-1", "spotify-theme-2" };
    static const char *const outside[] = { "cover-theme-0", "cover-theme-1", "cover-theme-2" };
    int theme = setting(SET_theme);
    for (int i = 0; i < UI_THEMES; ++i) {
        setting_set(SET_theme, i);
        frame(s, themes[i], now);
        s->closed = true;
        frame(s, outside[i], now);
        s->closed = false;
    }
    setting_set(SET_theme, theme);
    // Home's right softkey is for the music until it stops.
    now = go(s, ">", now);
    frame(s, "spotify-from-home", now);
    CHECK(s->app[0] == &spotify_app);
    now = go(s, "e", now);
    spotify_pause(true);
    now = later(s, now, 500);
    unsigned quiet = frame(s, "spotify-paused-home", now);
    now = go(s, ">", now);
    CHECK(s->page == CAMERA);
    now = go(s, "e", now);
    spotify_pause(false);
    now = later(s, now, 500);
    CHECK(spotify_now()->state == SPOTIFY_PLAYS && frame(s, "spotify-paused-home", now) != quiet);
    fake_phone_ring("555 0142");
    now = wait_ms(s, now, 700);
    CHECK(s->call && fake_spotify_hushed() && spotify_now()->state == SPOTIFY_PAUSED);
    press(s, "<", now);
    end_calls(s, now);
    now = wait_ms(s, now + 9000, 1000);
    CHECK(!fake_spotify_hushed() && spotify_now()->state == SPOTIFY_PLAYS);
    fake_phone_text("555 0142", "Are you there?");
    now = wait_ms(s, now, 300);
    CHECK(spotify_now()->state == SPOTIFY_PAUSED);
    now = wait_ms(s, now, 3000);
    CHECK(spotify_now()->state == SPOTIFY_PLAYS);
    // Its message goes, or the next tests find it.
    now = wait_ms(s, now, 6000);

    // Outside, the volume keys are the music's, and so is a headset's button everywhere.
    int was = setting(SET_media_volume), rings = setting(SET_ring_volume);
    setting_set(SET_media_volume, 50);
    os_key(s, HS_CLOSED, now);
    now = wait_ms(s, now, 300);
    CHECK(os_key(s, HS_VOLUME_UP, now) && os_key(s, HS_VOLUME_UP, now + 50));
    CHECK(setting(SET_media_volume) == 60 && setting(SET_ring_volume) == rings);
    CHECK(os_key(s, HS_MEDIA, now) && spotify_now()->state == SPOTIFY_PAUSED);
    now = wait_ms(s, now, 300);
    CHECK(!os_key(s, HS_VOLUME_UP, now));
    CHECK(os_key(s, HS_MEDIA, now) && spotify_now()->state == SPOTIFY_PLAYS);

    // A tap of the side button does the same, closed, open, locked and in another tool.
    for (int i = 0; i < 4; ++i) {
        if (i == 1) os_key(s, HS_OPENED, now);
        if (i == 2) CHECK(os_open(s, tool_find("clock"), now));
        s->locked = i == 3;
        now = wait_ms(s, now, 300);
        CHECK(!os_key(s, HS_SIDE, now) && spotify_now()->state == SPOTIFY_PLAYS);
        CHECK(os_key(s, HS_TAP, now) && spotify_now()->state == SPOTIFY_PAUSED);
        now = wait_ms(s, now, 300);
        CHECK(os_key(s, HS_TAP, now) && spotify_now()->state == SPOTIFY_PLAYS);
    }
    s->locked = false;
    // The music goes on with a tap for some minutes. After that it's for the time, and the cable's button still works.
    CHECK(os_key(s, HS_TAP, now) && spotify_now()->state == SPOTIFY_PAUSED);
    now = wait_ms(s, now, 300);
    os_tick(s, now += 4 * 60000);
    CHECK(os_key(s, HS_TAP, now) && os_key(s, HS_TAP, now) && spotify_now()->state == SPOTIFY_PAUSED);
    now = wait_ms(s, now, 300);
    os_tick(s, now += 6 * 60000);
    CHECK(!os_key(s, HS_TAP, now) && spotify_now()->state == SPOTIFY_PAUSED);
    CHECK(os_key(s, HS_MEDIA, now) && spotify_now()->state == SPOTIFY_PLAYS);
    now = wait_ms(s, now, 300);
    setting_set(SET_media_volume, was);
    return now;
}

static int64_t setting_up(struct phone *s, int64_t now)
{
    fake_spotify_empty();
    now = start(s, now);
    frame(s, "spotify-first", now);
    CHECK(!os_key(s, HS_MEDIA, now) && !os_key(s, HS_TAP, now));
    now = go(s, "o", now);
    frame(s, "spotify-address", now);
    for (int step = 0; step < SPOTIFY_STEPS; ++step) {
        char name[32];
        fake_spotify_setup(step);
        now = later(s, now, 300);
        snprintf(name, sizeof name, "spotify-step-%d", step);
        frame(s, name, now);
    }
    fake_spotify_setup(SPOTIFY_STEPS);
    now = later(s, now, 300);
    CHECK(spotify_account() == SPOTIFY_READY);
    frame(s, "spotify-ready", now);
    now = go(s, ">", now);
    frame(s, "spotify-account", now);
    now = go(s, "o", now);
    frame(s, "spotify-sure", now);
    now = go(s, "b", now);
    CHECK(spotify_account() == SPOTIFY_READY);
    now = go(s, "oo", now);
    CHECK(spotify_account() == SPOTIFY_NEW);
    fake_spotify_start();
    fake_spotify_expire();
    now = start(s, now);
    frame(s, "spotify-expired", now);
    return now;
}

void spotify_test(void)
{
    struct phone s = { .page = HOME };
    int64_t now = 9000000;
    now = lists(&s, now);
    now = searching(&s, now);
    now = seeking(&s, now);
    now = others(&s, now);
    setting_up(&s, now);
    fake_spotify_empty();
    os_leave_apps(&s);
}
