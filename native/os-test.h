#pragma once
#include <stdbool.h>
// Exits if a check fails. Only in builds that simulate the phone.
__attribute__((weak)) void os_test(bool frames);
bool save_frame(const char *name, bool cover);  // Raw RGB565 in the current folder
