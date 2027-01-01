#pragma once
#include <stdbool.h>
void os_test(bool frames);                      // Exits if a check fails
bool save_frame(const char *name, bool cover);  // Raw RGB565 in the current folder
