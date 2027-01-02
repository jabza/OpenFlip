// A made-up account behind flipchat.h, with people who don't exist. Nothing
// here reaches FlipChat.
#pragma once
#include "flipchat.h"

void fake_fc_start(int64_t now);             // Both accounts, with sample chats
void fake_fc_link(enum fc_net net, enum fc_link link, enum fc_trouble trouble);
void fake_fc_all(enum fc_link link, enum fc_trouble trouble);
void fake_fc_online(enum fc_online online);
void fake_fc_text(int chat, const char *from, const char *text); // Chats count from 1 in fake.c
void fake_fc_ring(int chat, bool video);     // A call comes
void fake_fc_gone(void);                     // And they give up
void fake_fc_word(const char *word);         // For make shots
#define FAKE_FC_LOST "07700 900000"          // Isn't on FlipChat
extern int fake_fc_reads;                    // Counts the messages that were read
extern char fake_fc_last[64];                // The last command, for the tests
enum { FAKE_FC_MUM = 1, FAKE_FC_FOOTBALL, FAKE_FC_ALEX, FAKE_FC_FLAT, FAKE_FC_JAMIE, FAKE_FC_RILEY, FAKE_FC_SAM,
       FAKE_FC_ELODIE, FAKE_FC_BOOKS };
