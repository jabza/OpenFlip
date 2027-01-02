// Asks for a journey by train on the phone's own screens: from, to, when, and back if wanted. The stations
// are on the phone, so nothing of this needs a network. Others borrow it and open something with the answer.
#pragma once
#include "../keys.h"
#include <stdbool.h>
#include <stdint.h>

enum { STATION_CODE = 5, JOURNEYS = 3, PEOPLE = 9 };
struct travellers { uint8_t adults, children, cards; char card[4]; };   // card is "" or as cards[] in trains.c has it
struct journey {
    char from[STATION_CODE], to[STATION_CODE];   // as stations-gb.h has them, without spaces
    int day, minute;                             // as in when.h
    int back, back_minute;                       // back is 0 for a single journey
    struct travellers who;
};
// Starts with the station to go to. A first key that isn't HS_NONE is already its first letter.
void trains_ask(enum handset_key first, void (*then)(const struct journey *j));
// What a station is called, by its three letters, or NULL
const char *station_name(const char *code);
// And back: its three letters by the name, however that writes "King's Cross (London)". False if there's no such station.
bool station_code(const char *name, char code[STATION_CODE]);
// The last journeys, newest first: the name of where it went, or NULL.
const char *trains_last(int i);
void trains_again(int i, void (*then)(const struct journey *j));
void trains_drop(int i);
void trains_forget(void);
