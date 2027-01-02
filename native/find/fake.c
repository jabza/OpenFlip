#define _GNU_SOURCE
// Answers that are always the same, for the PC build, the simulator and the
// tests. Each comes at the second look, so that the screen in between shows.
#include "fake.h"
#include "find.h"
#include "../os.h"
#include "../platform.h"
#include "../tools/trains.h"
#include "../when.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char asked;
static int looks;
static bool broken;

static const char places[] =
    "51.508039\t-0.128069\tTrafalgar Square\tLondon WC2N 5DN\n"
    "51.508929\t-0.128299\tNational Gallery\tTrafalgar Square, London WC2N 5DN\n"
    "51.508768\t-0.126745\tSt Martin-in-the-Fields\tTrafalgar Square, London WC2N 4JJ\n"
    "51.507351\t-0.127758\tCharing Cross\tLondon SW1A 2DX\n";
static const char near[] =
    "51.509100\t-0.126900\tCafé in the Crypt\tTrafalgar Square, London WC2N 4JJ\n"
    "51.509870\t-0.126420\tNotes\t31 St Martin's Lane, London WC2N 4ER\n"
    "51.510610\t-0.130490\tBar Italia\t22 Frith Street, London W1D 4RF\n";
static const char street[] = "51.508000\t-0.127600\t2 Northumberland Avenue\tLondon WC2N 5BY\n";
static const char articles[] =
    "Lighthouse\tStructure designed to emit light to aid navigation\n"
    "Lighthouse of Alexandria\tAncient lighthouse in Egypt\n"
    "Lighthouse keeper\tPerson who tends a lighthouse\n";

void fake_find(bool works) { broken = !works; }

void find_ask(char what, bool here, double latitude, double longitude, const char *language, const char *words)
{
    (void)here, (void)latitude, (void)longitude, (void)language;
    asked = *words || what == 'a' ? what : 0;
    looks = 0;
}

enum find_state find_look(char **answer)
{
    static char copy[sizeof places + sizeof near + sizeof articles];
    if (!asked) return FIND_NOTHING;
    if (!looks++) return FIND_BUSY;
    strcpy(copy, asked == 'p' ? places : asked == 'n' ? near : asked == 'a' ? street : articles);
    asked = 0;
    *answer = copy;
    return broken ? FIND_FAILED : FIND_DONE;
}

// --- trains ---

char fake_trains_asked[FIND_ASK_MAX];
static const char *trains;
static int train_looks;
static bool train_asked;
static char said[FIND_ANSWER_MAX];

void fake_trains(const char *answer) { trains = answer; }

static const char *at(int minute)
{
    static char text[8][6];
    static int next;
    char *out = text[next++ % 8];
    minute = (minute % 1440 + 1440) % 1440;
    snprintf(out, 6, "%02d:%02d", minute / 60, minute % 60);
    return out;
}

// One that leaves at this minute, six late, with its stops if it's the one that was asked about
static void train(char *out, size_t size, char what, const char *from, const char *to, int leave, int late, int now, bool stops)
{
    static const struct { const char *name; int minute; } hill[] = { { "Stalybridge", 13 }, { "Huddersfield", 31 }, { "Leeds", 55 } };
    bool over_hill = !strcmp(from, "MAN") && !strcmp(to, "YRK"), lands = what == 'a';
    int takes = over_hill ? 82 : 41;
    if (lands ? now >= leave + takes + late : now >= leave + late) return;
    size_t n = strlen(out);
    n += (size_t)snprintf(out + n, size - n, "T\t%s\t%s\t%s\t%s\t%s\t\t%s\t%s\t%s\n", at(leave), at(leave + late), at(leave + takes), at(leave + takes + late),
        lands ? "3" : leave - now <= 20 ? "14" : "", over_hill ? "TransPennine Express" : "Northern", over_hill ? "Newcastle" : station_name(to),
        late ? "This train is late from the depot" : "");
    if (!stops) return;
    n += (size_t)snprintf(out + n, size - n, "S\t%s\t%s\t%s\t%s\t%s\n", from, station_name(from), at(leave), at(leave + late), now >= leave + late ? "1" : "");
    for (int i = 0; over_hill && i < 3; ++i) {
        int there = leave + hill[i].minute;
        n += (size_t)snprintf(out + n, size - n, "S\tXXX\t%s\t%s\t%s\t%s\n", hill[i].name, at(there), at(there + late), now >= there + late ? "1" : "");
    }
    snprintf(out + n, size - n, "S\t%s\t%s\t%s\t%s\t\n", to, station_name(to), at(leave + takes), at(leave + takes + late));
}

void find_trains(const char *words)
{
    snprintf(fake_trains_asked, sizeof fake_trains_asked, "%s", words);
    train_looks = 0;
    train_asked = *words;
}

enum find_state find_trains_look(char **answer)
{
    char what, from[4], to[4], time[6];
    if (!train_asked) return FIND_NOTHING;
    if (!train_looks++) return FIND_BUSY;
    *said = 0;
    if (trains) snprintf(said, sizeof said, "%s", trains);
    else if (sscanf(fake_trains_asked, "%c %3s %3s %5s", &what, from, to, time) == 4) {
        int64_t wall = wall_clock(os_now());
        struct tm t;
        time_t seconds = (time_t)(wall / 1000);
        localtime_r(&seconds, &t);
        int now = t.tm_hour * 60 + t.tm_min;
        if (*time != '-') {
            int leave = atoi(time) * 60 + atoi(time + 3);
            if (leave < now - 720) leave += 1440;
            train(said, sizeof said, what, from, to, leave, 6, now, true);
        } else for (int i = 0; i < 4; ++i) train(said, sizeof said, what, from, to, now + 8 + i * 30, i == 1 ? 6 : 0, now, false);
    }
    train_asked = false;
    *answer = said;
    return broken ? FIND_FAILED : FIND_DONE;
}
