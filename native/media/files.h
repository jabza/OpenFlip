// What view.c needs from files.c.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

const char *media_home(void);             // Where the folders Pictures and Documents are
const char *media_card(void);
bool media_files_update(void);            // True if the thread finished something
int media_files_fd(void);
// A new file for what comes out of an archive, and the bytes that there is room for.
// media_untake() removes them.
int media_place(const char *name, char *path, size_t size, int64_t *room);
