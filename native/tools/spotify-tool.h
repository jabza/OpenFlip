// What the files of the Spotify tool share.
#pragma once
#include "app.h"
#include "spotify/spotify.h"

// spotify-setup.c: everything until the owner is signed in, and how to leave again.
// It has the whole screen while spotify_setup_shown() is true.
void spotify_setup_start(void);
void spotify_setup_account(void);        // From the first page's right softkey
bool spotify_setup_shown(void);
enum app_action spotify_setup_key(enum handset_key key); // APP_BACK from its first page
void spotify_setup_draw(void);
void spotify_setup_stop(void);

const char *spotify_trouble_title(enum spotify_trouble trouble);
const char *spotify_trouble_detail(enum spotify_trouble trouble); // Translated, or NULL
