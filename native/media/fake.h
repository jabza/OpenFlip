// What the tests and the screenshots change about the made-up pictures and documents.
#pragma once
#include "media.h"

#include <stdint.h>

extern int fake_media_delay;
extern enum media_state fake_media_state;  // Of every file. MEDIA_SHOWN is all well
extern enum media_kept fake_media_keeps;   // How saving one ends
extern int fake_media_letters;             // So many scanned letters as PDF files, older than the rest
extern bool fake_media_return;             // The first of them is a ticket there and back, with terms in between
extern const char *fake_media_password;    // Of every document, or NULL
// The view of a made-up picture, moved to the side by a part of its width, and turned
void fake_media_scene(int n, float aside, int turn, uint16_t *out, int w, int h);
