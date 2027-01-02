// Only for the simulator and the tests.
#pragma once
#include "spotify.h"

void fake_spotify_start(void);   // Signed in, with playlists and podcasts
void fake_spotify_empty(void);   // As on the first day
void fake_spotify_trouble(enum spotify_trouble trouble); // Of what is asked from now on
void fake_spotify_setup(int step); // The browser joins at 0, then each step is done
void fake_spotify_expire(void);  // The permission is over
bool fake_spotify_hushed(void);
const char *fake_spotify_queued(void); // The last one's name
