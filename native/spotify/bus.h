// What the Spotify service and the shell say to each other over D-Bus.
#pragma once

#define SPOTIFY_BUS "org.openflip.Spotify1"
#define SPOTIFY_BUS_PATH "/org/openflip/Spotify1"

// A list, and its first row that's wanted. The answer is how many it has in all,
// what went wrong, and some rows: kind, closed, length, day as 20261230, uri, name, by.
#define SPOTIFY_ASK_LIST "si"
#define SPOTIFY_ROWS "(ibiisss)"
#define SPOTIFY_A_LIST "iia" SPOTIFY_ROWS
// Spotify gives ten rows of some lists at a time and fifty of the others.
static inline int spotify_rows(const char *list)
{
    // The best of every kind comes as one page. More of one kind comes ten at a time.
    return !__builtin_strncmp(list, "find-", 5) || !__builtin_strncmp(list, "spotify:artist:", 15) ? 10 : 50;
}

#define SPOTIFY_PLAY "ssi" // A list or "", what of it or "", and its place

// Signals. Both come after every change and when somebody asks with Get.
// State, elsewhere, shuffle, saved, next, previous, seek, repeat. Then the item's
// kind, length, uri, name, by. Then album, its uri, the artist's uri, from, cover.
// Then the position in ms, and since when it's that on CLOCK_BOOTTIME or 0 if it stays.
// Last a number that's another one whenever something else comes next.
#define SPOTIFY_NOW "ibbbbbbi" "iisss" "sssss" "xxi"
// Account, trouble. Then the setup: Wi-Fi, joined, each step, percent, trouble, address, code, device.
#define SPOTIFY_ACCOUNT "ii" "bbbbbbiisss"
