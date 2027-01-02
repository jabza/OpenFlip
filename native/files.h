// Small files that last as long as the program. All there is on the PC, and what
// the phone falls back to when it can't write to its flash.
#pragma once
#include <stdbool.h>

enum { FILE_NAME = 24 };            // Bytes including the terminator
bool file_named(const char *name);  // Short, with no slash and no dot in front
int files_load(const char *name, void *data, int size); // The size, or -1
bool files_save(const char *name, const void *data, int size);
