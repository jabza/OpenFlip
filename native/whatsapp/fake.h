// A made-up account behind whatsapp.h, with people who don't exist. Nothing
// here reaches WhatsApp.
#pragma once
#include "whatsapp.h"

void fake_wa_start(int64_t now);             // Linked, with sample chats
void fake_wa_link(enum wa_link link, enum wa_trouble trouble);
void fake_wa_online(enum wa_online online);
void fake_wa_text(int chat, const char *from, const char *text); // Chats count from 1 in fake.c
void fake_wa_ring(int chat);                 // A call that nobody here can answer
void fake_wa_word(const char *word);         // For make shots
#define FAKE_WA_LOST "07700 900000"          // Isn't on WhatsApp
extern int fake_wa_reads;                    // Counts the messages that were read
extern char fake_wa_last[64];                // The last command, for the tests
enum { FAKE_WA_MUM = 1, FAKE_WA_FOOTBALL, FAKE_WA_ALEX, FAKE_WA_FLAT, FAKE_WA_JAMIE, FAKE_WA_RILEY, FAKE_WA_SAM,
       FAKE_WA_ELODIE, FAKE_WA_BOOKS };
