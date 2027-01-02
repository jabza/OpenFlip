// Made-up accounts behind talk.h, with people who don't exist. Nothing here reaches
// Signal or Telegram.
#pragma once
#include "talk.h"

void fake_talk_start(int64_t now);             // Both accounts, with sample chats
void fake_talk_link(enum talk_net net, enum talk_link link, enum talk_trouble trouble);
void fake_talk_all(enum talk_link link, enum talk_trouble trouble);
void fake_talk_online(enum talk_online online);
void fake_talk_text(int chat, const char *from, const char *text); // Chats count from 1 in fake.c
void fake_talk_ring(int chat, bool video);     // A call comes
void fake_talk_gone(void);                     // And they give up
void fake_talk_word(const char *word);         // For make shots
#define FAKE_TALK_LOST "07700 900000"          // Is on neither of them
extern int fake_talk_reads;                    // Counts the messages that were read
extern char fake_talk_last[64];                // The last command, for the tests
enum { FAKE_TALK_MUM = 1, FAKE_TALK_FOOTBALL, FAKE_TALK_ALEX, FAKE_TALK_FLAT, FAKE_TALK_JAMIE, FAKE_TALK_RILEY, FAKE_TALK_SAM,
       FAKE_TALK_ELODIE, FAKE_TALK_BOOKS };
