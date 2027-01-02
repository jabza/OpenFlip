// A line to one openflip-media: starting it, memory for pictures, questions, answers.
#pragma once
#include "link.h"

struct media_line {
    int fd, memory;                       // Begin with -1 in both
    uint32_t number;                      // Of the last question
    uint8_t *shared;                      // Its slots. Only the other side writes there
};
bool media_line_open(struct media_line *l, bool film); // False if that isn't possible now
bool media_line_ask(struct media_line *l, struct media_ask *ask, int beside);
int media_line_hear(struct media_line *l, struct media_answer *a); // 1, 0 if nothing has come, or -1 if it's gone
void media_line_close(struct media_line *l);  // Ends the process. What it drew stays
void media_line_forget(struct media_line *l); // That too
enum media_state media_line_state(int result);
int media_line_file(const char *path);    // Opens a plain file, or -1
// The other side may have been taken over by a file, so its text is only letters once
// they have been looked at. free() it.
char *media_line_text(const void *from, int size);
