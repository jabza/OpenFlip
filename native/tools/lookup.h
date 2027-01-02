// A list of what fits some words, looked up by openflip-find: places, what is near
// or articles of Wikipedia. Others borrow it to have one chosen.
#pragma once
#include "keys.h"
#include "places.h"

// The title says what is asked for. A first key that isn't HS_NONE is already the
// first letter. Then gets what was chosen, and opens something with it.
void lookup_place(const char *title, enum handset_key first, void (*then)(const struct spot *s));
void lookup_article(const char *title, enum handset_key first, void (*then)(const char *article));
void lookup_near(void (*then)(const struct spot *s));    // starts with kinds, such as a cafe
