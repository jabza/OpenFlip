// Looks something up on the web for a screen: a place, what is near, an article.
// The shell never talks to the network itself. It asks openflip-find, which
// systemd starts for one question and which can do nothing else.
//
// A question is one packet of four lines: what, where the phone is as
// "latitude longitude" or nothing, the language, and the words. What is
//   p   places that fit the words, near ones first
//   n   the nearest of a kind, such as cafe. The words are OpenStreetMap's own
//   a   the address of the phone's own place. No words
//   w   articles of Wikipedia whose title begins like the words
// The answer is one packet too. Its first line is "ok" or "no", without a
// connection. Each further line is one result, the best first, with a tab between
// its fields: latitude, longitude, name and address, or title and description.
#pragma once
#include <stdbool.h>
#include <stddef.h>

enum { FIND_ASK_MAX = 512, FIND_ANSWER_MAX = 8192, FIND_RESULTS = 12 };
#define FIND_SOCKET "/run/openflip-find.sock"

// One question at a time. A new one drops the one before, and "" only does that.
void find_ask(char what, bool here, double latitude, double longitude, const char *language, const char *words);
enum find_state { FIND_NOTHING, FIND_BUSY, FIND_FAILED, FIND_DONE };
// Never waits. The answer, without its first line, stays valid until the next call.
enum find_state find_look(char **answer);
// The next line of an answer, cut into `count` fields. False at its end.
bool find_line(char **answer, char *fields[], int count);
