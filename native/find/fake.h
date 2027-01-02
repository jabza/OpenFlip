// What the PC build, the simulator and the tests can set.
#pragma once
#include <stdbool.h>
__attribute__((weak)) void fake_find(bool works);   // false: as without a connection
// Trains: NULL makes up an answer that fits the question and the clock. "" is one without the train.
__attribute__((weak)) void fake_trains(const char *answer);
extern __attribute__((weak)) char fake_trains_asked[];  // The words of the last question
