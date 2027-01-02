// Words for one key press per letter, as in "4663" for "good". The editor asks
// for them. The list is in words-en.c, and the words that the owner chose or
// spelled come before it.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { WORD_SIZE = 32, WORD_KEYS = 23 }; // Bytes with the final zero, and keys

// The i-th best word for these keys, 1 to 9. First those of just that length, the
// most likely one first, then longer ones that start like that. Apostrophe and
// hyphen are on key 1. Names come with their capitals. False after the last one.
bool words_match(const char *digits, int i, char *out, size_t size);
// The keys that spell this word. False if it has other characters than letters,
// apostrophes and hyphens, or is too long.
bool words_keys(const char *word, char out[WORD_KEYS + 1]);
// Call it for each word that the owner accepted. It does nothing if that was the
// first choice anyway. Otherwise it goes before all others with the same keys, and
// one that isn't in the list is kept. Never call it for a password.
void words_learn(const char *word);
// Saves what was learned, a little later, so that no key has to wait for it.
void words_tick(int64_t now);
int64_t words_due(int64_t now); // When to call words_tick(), or APP_IDLE

// The list: each word and then a character that no word has. The later that one
// is in ASCII, the more common the word. In the order of their keys, and with the
// same keys the most common one first.
extern const char words_en[];
extern const int words_en_size;
