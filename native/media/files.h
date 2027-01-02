// What view.c needs from files.c.
#pragma once
#include <stdbool.h>

const char *media_home(void);             // Where the folders Pictures and Documents are
const char *media_card(void);
bool media_files_update(void);            // True if the thread finished something
int media_files_fd(void);
void media_files_close(void);
