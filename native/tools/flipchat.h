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
const char *chat_call(const struct fc_message *m); // What became of a call
void chat_about(char *out, int size, enum fc_type type, const char *text); // One line of it
void chat_first_name(char *out, int size, const char *name);

// flipchat-join.c: Signal and Telegram accounts on this phone.
const char *chat_net(enum fc_net net);         // Its name
enum ui_icon chat_net_icon(enum fc_net net);
void join_open(void);                          // To choose one
void join_one(enum fc_net net);
void join_solved(const char *answer);          // What the puzzle in the Browser opened
enum join_did { JOIN_STAYS, JOIN_LEAVES, JOIN_IGNORES };
enum join_did join_key(enum handset_key key, int64_t now);
void join_draw(int64_t now);
int64_t join_next(int64_t now);
bool join_typing(void);

// flipchat-info.c: a person or a group, and the settings.
void info_open(int64_t chat);
enum info_did { INFO_LEAVES, INFO_STAYS, INFO_WRITES }; // The last one to info_who()
enum info_did info_key(enum handset_key key, int64_t now);
void info_who(char number[FC_NUMBER]);
void info_draw(int64_t now);
void choices_open(void);
enum choice_did { CHOICE_LEAVES, CHOICE_STAYS, CHOICE_JOINS }; // The last one with choices_net()
enum choice_did choices_key(enum handset_key key, int64_t now);
enum fc_net choices_net(void);
void choices_draw(int64_t now);
