// The tables that scripts/lang.py writes. Only lang.c reads them.
#pragma once
#include <stddef.h>

struct language { int number; const char *code, *name; const char *const *words; };
extern const struct language languages[];  // English first, without words
extern const int language_count, lang_words;
extern const char *const lang_keys[];      // In the order of strcmp
