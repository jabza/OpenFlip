// Reads JSON where it lies, without a copy. Spotify's answers are long and little of
// them is needed. Nothing here trusts the text: what isn't as it should be is absent.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool json_good(const char *text);                       // One whole value, and nothing else. Check it first
// The value at a path such as "item/album/images/0/url", or NULL.
const char *json_at(const char *value, const char *path);
const char *json_first(const char *list);               // Of an array, or NULL
const char *json_next(const char *element);
bool json_text(const char *value, char *out, size_t size); // Cut if it's too long. "" and false if it's no text
bool json_is(const char *value, const char *text);      // A text without escapes, or true, false, null
int64_t json_number(const char *value, int64_t otherwise);
size_t json_quote(char *out, size_t size, const char *text); // With its quotes. 0 if it doesn't fit
