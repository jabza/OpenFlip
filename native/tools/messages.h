// What the files of Messages share. Other Tools open a conversation with
// app_show("messages", number).
#pragma once
#include "keys.h"
#include "phone/phone.h"
#include "ui.h"

// messages-thread.c draws one conversation as a chat. The chosen message moves
// with Up and Down and keeps its place while others come and go.
void thread_open(const char *number, bool end); // At the start or the end of the newest
bool thread_scroll(enum handset_key key);       // True if it moved
bool thread_draw(int64_t now);                  // True if the newest message is in view
bool thread_chosen(struct sms *out);            // False if there are no messages

// messages-text.c
// How full the last of the joined texts is, and how many there are.
struct sms_size { int used, room, parts; };
struct sms_size sms_size(const char *text);
// Changes what the fonts can't show, in place. It never gets longer.
void readable(char *text);
// Takes one line off the text, as wide as room. It ends at a space, or inside a word
// that is longer than a line. False after the last one.
bool take_line(const char **text, char *line, int size, int room, enum ui_font font);
