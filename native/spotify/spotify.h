// What the native screens know about Spotify: what plays, what the owner has
// there, and how far the setup is.
//
// Reads answer at once from what has arrived. Commands only ask, and their effect
// comes with spotify_update() returning true. link.c talks to the service and
// fake.c simulates it for the PC and the browser.
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum {
    SPOTIFY_URI = 64,       // Bytes including the terminator, for all of them
    SPOTIFY_NAME = 96,
    SPOTIFY_WORDS = 64,     // What is searched for
    SPOTIFY_LIST = 80,      // A list's name: see below
    SPOTIFY_PATH = 128
};

// --- the account ---

enum spotify_account {
    SPOTIFY_UNKNOWN,        // The service hasn't said yet
    SPOTIFY_NEW,            // Something of the setup is missing
    SPOTIFY_SIGN_IN,        // Six months are over, or the owner took the permission back
    SPOTIFY_READY
};
enum spotify_trouble {
    SPOTIFY_FINE, SPOTIFY_OFFLINE,
    SPOTIFY_BUSY,           // More questions than Spotify allows. It goes on later
    SPOTIFY_REFUSED,        // Spotify answered with something else
    SPOTIFY_NO_PREMIUM,
    SPOTIFY_OLD,            // The player has expired and no new one came
    SPOTIFY_SILENT,         // The player doesn't start, or ended
    SPOTIFY_FULL            // No room on the phone
};
void spotify_open(bool open); // While the tool is, the player stands ready
enum spotify_account spotify_account(void);
enum spotify_trouble spotify_trouble(void); // Of the last thing that was asked

// The setup happens in a browser on a computer or another phone, as the keys are
// far too long for a keypad. While it's open, this phone has a page for it on the
// Wi-Fi. Only who sees the code on this screen gets in.
enum spotify_step { SPOTIFY_KEY, SPOTIFY_APP, SPOTIFY_PERMIT, SPOTIFY_CHOOSE, SPOTIFY_STEPS };
struct spotify_setup {
    bool wifi;              // Without it there's no page
    bool joined;            // A browser has opened it with the code
    bool done[SPOTIFY_STEPS];
    int percent;            // Of the player's download, or -1
    enum spotify_trouble trouble;
    char address[40];       // "192.168.1.20:8080"
    char code[8];
    char device[32];        // As Spotify's own apps show this phone
};
struct spotify_setup spotify_setup(void);
void spotify_setup_open(bool open);
void spotify_forget(void);  // Signs out here and deletes everything

// --- what plays ---

enum spotify_kind { SPOTIFY_SONG, SPOTIFY_EPISODE, SPOTIFY_ALBUM, SPOTIFY_PLAYLIST, SPOTIFY_ARTIST, SPOTIFY_SHOW };
struct spotify_item {
    enum spotify_kind kind;
    bool closed;            // A playlist of somebody else. It plays, but Spotify doesn't say what's in it
    int length;             // In seconds, or how many are in it. 0 if that isn't known
    int day;                // As in when_number(), of an episode
    char uri[SPOTIFY_URI], name[SPOTIFY_NAME], by[SPOTIFY_NAME]; // Artists, owner, publisher or show
};

enum spotify_playing { SPOTIFY_NOTHING, SPOTIFY_LOADING, SPOTIFY_PLAYS, SPOTIFY_PAUSED };
enum spotify_repeat { SPOTIFY_ONCE, SPOTIFY_ALL, SPOTIFY_ONE };
struct spotify_now {
    enum spotify_playing state;
    bool elsewhere;         // Another device has taken over
    bool shuffle, saved, next, previous, seek; // The last three can be done now
    enum spotify_repeat repeat;
    struct spotify_item item;
    char album[SPOTIFY_NAME], album_uri[SPOTIFY_URI]; // Or the show
    char artist_uri[SPOTIFY_URI];
    char from[SPOTIFY_NAME]; // The playlist or the album it comes from
    char cover[SPOTIFY_PATH]; // A picture, once it's here
};
const struct spotify_now *spotify_now(void);
int64_t spotify_position(int64_t now); // In ms

// From a list, so that the next ones follow. Without one only the item plays. A
// list on its own begins with its first.
void spotify_play(const char *list, const struct spotify_item *item, int place);
void spotify_pause(bool pause);
void spotify_skip(int way);  // 1 or -1
void spotify_seek(int64_t ms);
void spotify_shuffle(bool on);
void spotify_set_repeat(enum spotify_repeat repeat);
void spotify_queue(const struct spotify_item *item);
void spotify_save(const struct spotify_item *item, bool save);

// --- lists ---

// Spotify's own address of an album, a playlist, a show or an artist, or one of
// these. A search has the words after it, such as "find blue" for the best of
// every kind and "find-album blue" for more albums.
#define SPOTIFY_LIKED "liked"
#define SPOTIFY_PLAYLISTS "playlists"
#define SPOTIFY_ALBUMS "albums"
#define SPOTIFY_SHOWS "shows"
#define SPOTIFY_RECENT "recent"
#define SPOTIFY_NEXT "next"   // What follows the song that plays

// How many it has, or -1 while that isn't known. Asks for it if it's not here.
int spotify_count(const char *list);
// False while the row is on its way.
bool spotify_row(const char *list, int i, struct spotify_item *out);
enum spotify_trouble spotify_list_trouble(const char *list);
void spotify_again(const char *list); // Asks once more

// --- for the shell ---

struct pollfd;
bool spotify_update(int64_t now);
int spotify_wait(struct pollfd *peer, int timeout, int64_t now);
// Each tick. Somebody calls or an alarm rings: the music waits until it's over.
void spotify_hush(bool hush);
