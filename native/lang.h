// The owner's language. Texts are written in English where they are shown, and
// T() looks them up when they are drawn. A text without a translation stays
// English. After a change run scripts/lang.py, which keeps lang/*.po complete.
#pragma once

// For texts that are ready to show. A text|hint says which of two meanings it has.
// The kit does it by itself for softkeys, notes, questions and empty screens.
#ifdef __GNUC__
__attribute__((format_arg(1)))
#endif
const char *T(const char *english);
// Marks a text in a table, for a T() where it is drawn.
#define N_(text) text

// For a list. Number is what SET_language keeps.
int lang_count(void);
int lang_number(int i);
const char *lang_name(int i);        // In that language
const char *lang_code(void);         // "de", of the one in use
void lang_use(int number);
int lang_of_country(int country);    // By the network's mobile code, or -1
