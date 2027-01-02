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
//   t   trains in Great Britain, from National Rail's Live Departure Board, for native/tools/train-live.c. The words are
//       "d FROM TO 09:05 OFFSET WINDOW KEY": trains that leave FROM for TO, OFFSET minutes from now and WINDOW minutes
//       on. With "a" those that arrive at TO. The time is when the wanted one leaves FROM by the timetable, or "-".
//       KEY is the owner's own, and goes only there
// The answer is one packet too. Its first line is "ok" or "no", without a
// connection. Each further line is one result, the best first, with a tab between
// its fields: latitude, longitude, name and address, or title and description.
// A train is "T", when it leaves FROM by the timetable and as expected, when it arrives at TO in the same way, the
// platform at the station that was asked, "x" if it's cancelled or "b" for a bus, the company, where it goes, and why
// it's late. The wanted one has its stops after it: "S", code, name, time, expected time, "1" if it was there. An
// expected time is "09:12", "?" if nobody knows, or "x" if it doesn't stop there.
// A single "R" means that National Rail refused, as it does with a wrong key.
#pragma once
#include <stdbool.h>
#include <stddef.h>

enum { FIND_ASK_MAX = 512, FIND_ANSWER_MAX = 8192, FIND_RESULTS = 12, FIND_KEY = 129 };
#define FIND_SOCKET "/run/openflip-find.sock"

// One question at a time. A new one drops the one before, and "" only does that.
void find_ask(char what, bool here, double latitude, double longitude, const char *language, const char *words);
enum find_state { FIND_NOTHING, FIND_BUSY, FIND_FAILED, FIND_DONE };
// Never waits. The answer, without its first line, stays valid until the next call.
enum find_state find_look(char **answer);
// The same for trains, which are asked for while nobody looks. It's a line of its own, so neither drops the other's question.
void find_trains(const char *words);
enum find_state find_trains_look(char **answer);
// The next line of an answer, cut into `count` fields. False at its end.
bool find_line(char **answer, char *fields[], int count);
