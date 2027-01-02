// What link.c and fake.c do for the chats over the internet. talk.c puts the texts of
// the phone network beside them and hands everything on. These are the functions of
// talk.h that both kinds have, for Signal and Telegram alone.
#pragma once
#include "talk.h"

const struct talk_chat *net_chats(int *count); // Archived ones too, in any order
bool net_chat(int64_t id, struct talk_chat *out);
int net_unread(void);
void net_open(int64_t chat);
void net_typing(int64_t chat);
void net_draft(int64_t chat, char out[TALK_TEXT]);
void net_draft_save(int64_t chat, const char *text);
void net_mark(int64_t chat, enum talk_mark mark, bool on);
void net_clear(int64_t chat);
void net_find(const char *number);
enum talk_search net_found(int64_t chat[TALK_NETS]);
void net_group(enum talk_net net, const char *name, const char *const *numbers, int count);
int net_message_count(int64_t chat);
bool net_message(int64_t chat, int back, struct talk_message *out);
int net_message_back(int64_t chat, int64_t id);
void net_send(int64_t chat, const char *text, int64_t answers);
void net_send_place(int64_t chat, double latitude, double longitude);
void net_send_person(int64_t chat, const char *name, const char *number);
void net_retry(int64_t message);
void net_delete(int64_t message, bool everyone);
void net_star(int64_t message, bool on);
void net_forward(int64_t message, int64_t chat);
int net_starred_count(void);
bool net_starred(int i, int64_t *chat, struct talk_message *out); // The newest first
bool net_update(int64_t now);
