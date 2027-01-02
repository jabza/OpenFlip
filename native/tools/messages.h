// What the files of Messages share. Other Tools open a chat with
// app_show("messages", number), or with what talk_key() gives.
#pragma once
#include "keys.h"
#include "ui.h"
#include "talk/talk.h"

bool messages_film(void);                      // One plays, so the screen stays on
bool messages_sound(void);                     // It plays or records, so music waits

// messages-chat.c draws one chat. Its last row is the field for a new message.
// The chosen row moves with Up and Down and keeps its place while others come and go.
void chat_open(int64_t chat, int64_t message); // At this message, or 0 for what is new
void chat_close(void);
bool chat_scroll(enum handset_key key);
void chat_end(void);                           // To the field
bool chat_chosen(struct talk_message *out);      // False on the field
void chat_draw(int64_t now, int bottom, bool writing); // Above this height, and without the field while writing
// What stands for a message without words, such as "Photo"
const char *chat_kind(enum talk_type type);
const char *chat_hint(enum talk_net net);      // What an empty field says
const char *chat_call(const struct talk_message *m); // What became of a call
void chat_about(char *out, int size, enum talk_type type, const char *text); // One line of it
void chat_first_name(char *out, int size, const char *name);

// messages-text.c
// How full the last of the joined texts is, and how many there are.
struct sms_size { int used, room, parts; };
struct sms_size sms_size(const char *text);
// Changes what the fonts can't show, in place. It never gets longer.
void readable(char *text);
// Takes one line off the text, as wide as room. It ends at a space, or inside a word
// that is longer than a line. False after the last one.
bool take_line(const char **text, char *line, int size, int room, enum ui_font font);
// Addresses of web pages in a text, by where they begin and end.
enum { LINKS_MOST = 6, LINK_SIZE = 2048 };
struct link { int from, to; };
int find_links(const char *text, struct link out[LINKS_MOST]);
bool link_address(const char *text, const struct link *link, char out[LINK_SIZE]); // Complete, for the Browser

// messages-join.c: Signal and Telegram accounts on this phone.
const char *chat_net(enum talk_net net);         // Its name, also for texts
enum ui_icon chat_net_icon(enum talk_net net);
void join_open(void);                          // To choose one, or where it was left
void join_one(enum talk_net net);
enum join_did { JOIN_STAYS, JOIN_LEAVES, JOIN_IGNORES };
bool join_done(void);                          // It worked
bool join_asks(void);                          // Signal wants a puzzle solved before messages go on
void join_puzzle(void);                        // Shows that
bool join_puzzling(void);
enum join_did join_key(enum handset_key key, int64_t now);
void join_draw(int64_t now);
int64_t join_next(int64_t now);
bool join_typing(void);

// messages-info.c: a person or a group, and the settings.
void info_open(int64_t chat);
enum info_did { INFO_LEAVES, INFO_STAYS, INFO_WRITES }; // The last one to info_who()
enum info_did info_key(enum handset_key key, int64_t now);
void info_who(char number[TALK_NUMBER]);
void info_draw(int64_t now);
void choices_open(void);
enum choice_did { CHOICE_LEAVES, CHOICE_STAYS, CHOICE_JOINS }; // The last one with choices_net()
enum choice_did choices_key(enum handset_key key, int64_t now);
enum talk_net choices_net(void);
void choices_draw(int64_t now);
