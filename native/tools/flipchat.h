// What the files of FlipChat share. Other Tools open a chat with
// app_show("flipchat", number).
#pragma once
#include "keys.h"
#include "ui.h"
#include "flipchat/flipchat.h"

bool flipchat_film(void);                      // One plays, so the screen stays on

// flipchat-chat.c draws one chat. Its last row is the field for a new message.
// The chosen row moves with Up and Down and keeps its place while others come and go.
void chat_open(int64_t chat, int64_t message); // At this message, or 0 for what is new
void chat_close(void);
bool chat_scroll(enum handset_key key);
void chat_end(void);                           // To the field
bool chat_chosen(struct fc_message *out);      // False on the field
void chat_draw(int64_t now, int bottom, bool writing); // Above this height, and without the field while writing
// What stands for a message without words, such as "Photo"
const char *chat_kind(enum fc_type type);
void chat_about(char *out, int size, enum fc_type type, const char *text); // One line of it
void chat_first_name(char *out, int size, const char *name);

// flipchat-link.c joins this phone to the owner's account.
void link_open(void);
enum link_step { LINK_STAYS, LINK_LEAVES, LINK_IGNORES };
enum link_step link_key(enum handset_key key, int64_t now);
void link_draw(int64_t now);
int64_t link_next(int64_t now);
bool link_typing(void);

// flipchat-info.c: a person or a group, and the settings.
void info_open(int64_t chat);
bool info_key(enum handset_key key, int64_t now);  // False to go back
void info_draw(int64_t now);
void choices_open(void);
bool choices_key(enum handset_key key, int64_t now);
void choices_draw(int64_t now);
