// A made-up account behind flipchat.h, with people who don't exist. Nothing
// here reaches FlipChat.
#pragma once
#include "flipchat.h"

void fake_fc_start(int64_t now);             // Linked, with sample chats
void fake_fc_link(enum fc_link link, enum fc_trouble trouble);
void fake_fc_online(enum fc_online online);
void fake_fc_text(int chat, const char *from, const char *text); // Chats count from 1 in fake.c
void fake_fc_ring(int chat);                 // A call that nobody here can answer
void fake_fc_word(const char *word);         // For make shots
#define FAKE_WA_LOST "07700 900000"          // Isn't on FlipChat
extern int fake_fc_reads;                    // Counts the messages that were read
extern char fake_fc_last[64];                // The last command, for the tests
enum { FAKE_WA_MUM = 1, FAKE_WA_FOOTBALL, FAKE_WA_ALEX, FAKE_WA_FLAT, FAKE_WA_JAMIE, FAKE_WA_RILEY, FAKE_WA_SAM,
       FAKE_WA_ELODIE, FAKE_WA_BOOKS };
