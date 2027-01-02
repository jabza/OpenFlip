// What a National Rail eTicket says, from the lines of its PDF page. All shops in Great Britain send the same page:
// date and station codes, kind of ticket, route, passenger, and the trains if it's only for these.
#pragma once
#include "trains.h"
#include <stdbool.h>

struct ticket_train {
    char from[40], to[40];
    int leave, arrive;                        // Minutes after midnight, or -1
    char name[64], seat[24];                  // "Train to Edinburgh" and the company. "Coach A Seat 14", or empty
};
struct ticket {
    char from[STATION_CODE], to[STATION_CODE];
    int day, leave;                           // As in when.h, and minutes after midnight. 0 and -1 if they aren't there
    char kind[48], route[64], who[32], number[16], seat[32]; // Empty if they aren't there
    struct ticket_train train[6];
    int trains;                               // 0 for a ticket that's good for any train
};
// The lines are as media_part.lines gives them. False if there are no stations, and then nothing of it counts.
bool ticket_read(struct ticket *t, const char *lines);
