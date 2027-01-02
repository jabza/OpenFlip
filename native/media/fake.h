// What the tests and the screenshots change about the made-up pictures and documents.
#pragma once
#include "media.h"

extern int fake_media_delay;
extern enum media_state fake_media_state;  // Of every file. MEDIA_SHOWN is all well
extern enum media_kept fake_media_keeps;   // How saving one ends
extern const char *fake_media_password;    // Of every document, or NULL
