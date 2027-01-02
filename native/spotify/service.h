// What the files of openflip-spotify know of each other. All of it runs on one
// thread: nothing here waits, and every answer comes later through a callback.
#pragma once

#include "spotify.h"
#include <stddef.h>
#include <systemd/sd-event.h>

#ifndef SPOTIFY_FOLDER
#define SPOTIFY_FOLDER "/var/lib/openflip-spotify"
#endif
// The tests have servers of their own.
#ifndef SPOTIFY_API
#define SPOTIFY_API "https://api.spotify.com/v1"
#define SPOTIFY_ACCOUNTS "https://accounts.spotify.com"
#define SPOTIFY_PLAYER "https://soloist-builds.spotifycdn.com/soloist_release_arm32.tar.gz"
#define SPOTIFY_COVERS "https://"
#define SPOTIFY_WIFI "wlan0"
#endif
#define SPOTIFY_DEVICE "OpenFlip" // What Spotify's own apps call this phone

extern sd_event *loop;
int64_t clock_ms(void);                 // Goes on while the phone sleeps
// Once, in so many ms. Less than 0 stops it.
void timer(sd_event_source **source, int64_t ms, sd_event_time_handler_t then);
bool on_wifi(char address[16]);         // And the phone's address there
bool good_id(const char *id);           // Letters and digits, as in Spotify's addresses
void changed(void);                     // Something the shell shows is different
// Writes the whole file or leaves the old one.
bool keep_file(const char *name, const char *text, size_t size);

// --- net.c: HTTPS ---

struct net_ask {
    const char *method, *url;           // NULL is GET
    const char *body, *type, *bearer;
    int file;                           // Where it goes instead of into memory, or 0
    size_t most;                        // Bytes. More is an error
    void (*progress)(int percent);
};
// Status 0: no connection, or it broke off. Wait: seconds, if the server named them.
typedef void (*net_done)(int status, const char *body, int wait, void *ctx);
bool net_start(void);
void net_send(const struct net_ask *ask, net_done done, void *ctx); // Done is always called, and never at once
void net_stop(void);                    // Except now

// --- web.c: the owner's account over Spotify's Web API ---

// The answer is good JSON, or NULL.
typedef void (*web_done)(enum spotify_trouble trouble, int status, const char *answer, void *ctx);
void web_start(void);
void web_ask(const char *method, const char *path, const char *body, web_done done, void *ctx);
bool web_has_client(void), web_signed_in(void), web_expired(void);
const char *web_user(void);
bool web_answers(void);                 // It did within the last minute
bool web_client(const char *id);        // False if it can't be one
void web_permit_address(char *out, size_t size); // Spotify's page where the owner agrees
bool web_permit(const char *address, void (*done)(enum spotify_trouble)); // Where that page led
void web_forget(void);

// --- build.c: Spotify's player, which comes from Spotify and ends after 90 days ---

bool build_here(void), build_aged(void), build_busy(void);
int build_percent(void);                // Or -1
void build_fetch(void (*done)(enum spotify_trouble));
void build_forget(void);
#define BUILD_PROGRAM SPOTIFY_FOLDER "/player/soloist"

// --- player.c: runs it and talks to it ---

enum { PLAYER_OLD = 10 };               // Its exit code when it has expired
extern struct spotify_now player_now;   // Except saved and cover
extern char player_cover[256];          // Where its picture is
bool player_keyed(void), player_paired(void), player_runs(void), player_ready(void);
void player_key(const char *key, void (*done)(bool good));
void player_start(void (*ended)(int code));
void player_stop(void);
void player_forget(void), player_unkey(void), player_unpair(void);
bool player_say(const char *format, ...) __attribute__((format(printf, 1, 2))); // What follows "type":"command",
void player_position(int64_t *ms, int64_t *at); // Where it was at a time of clock_ms()
int player_next(struct spotify_item *out, int most);
extern int player_changes;              // How often that was another one

// --- library.c: lists ---

enum { PAGE_ITEMS = 50 };
struct page {
    int total, count;
    enum spotify_trouble trouble;
    struct spotify_item items[PAGE_ITEMS];
};
void library_read(const char *list, int from, void (*done)(const struct page *page, void *ctx), void *ctx);

// --- setup.c: the page for the owner's computer ---

void setup_open(bool open);
bool setup_joined(void);                // A browser showed the code
const char *setup_address(void), *setup_code(void);
void setup_say(const char *wrong);      // On the page, in red

// --- service.c, for the page ---

struct setup_now { bool done[SPOTIFY_STEPS]; int percent; enum spotify_trouble trouble; };
struct setup_now service_setup(void);
const char *service_take(enum spotify_step step, const char *text); // What's wrong with it, or NULL
