#define _POSIX_C_SOURCE 200809L
// Nothing is saved, played or woken. For the PC build and the simulator.
#include "platform.h"
#include "files.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

// The simulator keeps files in the browser and has time zones of its own.
void (*fake_saved)(const char *name, const void *data, int size);
__attribute__((weak)) void fake_zone(const char *name) { (void)name; }

int store_load(const char *name, void *data, int size) { return files_load(name, data, size); }
bool store_save(const char *name, const void *data, int size)
{
    if (!files_save(name, data, size)) return false;
    if (fake_saved) fake_saved(name, data, size);
    return true;
}

// A card with two tunnels and a file that isn't one
static const struct { const char *name, *text; } card[] = {
    { "printer.conf", "paper=a4\n" },
    { "wg-NL-12.conf", "[Interface]\nPrivateKey = none\n" },
    { "wg-UK-3.conf", "[Interface]\nPrivateKey = none\n" },
};
bool fake_card = true;
int card_find(const char *ending, char names[][CARD_NAME], int max)
{
    (void)ending;
    int n = 0;
    for (; fake_card && n < max && n < (int)(sizeof card / sizeof *card); ++n) strcpy(names[n], card[n].name);
    return n;
}
int card_load(const char *name, char *text, int size)
{
    for (size_t i = 0; i < sizeof card / sizeof *card; ++i) {
        int n = (int)strlen(card[i].text);
        if (!strcmp(card[i].name, name) && n < size) return strcpy(text, card[i].text), n;
    }
    return -1;
}

// Scripts set the time, so that pictures and tests don't depend on the date.
int64_t fake_wall_offset;
enum clock_state fake_clock = CLOCK_SET;
enum clock_state clock_state(void) { return fake_clock; }
int64_t wall_clock(int64_t now)
{
    return fake_wall_offset ? now + fake_wall_offset : (int64_t)time(NULL) * 1000;
}
void clock_show(int64_t now, int64_t wall_ms) { fake_wall_offset = wall_ms ? wall_ms - now : 0; }

static int64_t since_start(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
int64_t (*fake_now)(void) = since_start; // A script runs on a clock of its own.
bool clock_set(int64_t wall_ms)
{
    fake_wall_offset = wall_ms - fake_now();
    return true;
}
void zone_set(const char *rule, const char *name)
{
    fake_zone(name);
#ifdef __wasm__
    (void)rule;
#else
    setenv("TZ", rule, 1);
    tzset();
#endif
}

enum alert fake_alert;
int fake_plays;
void alert_play(enum alert alert) 
{
    if (alert < fake_alert) return;
    fake_alert = alert;
    ++fake_plays;
}
void alert_stop(void) { fake_alert = ALERT_NONE; }

void random_bytes(void *out, int size)
{
    for (unsigned char *p = out; size--; ++p) *p = (unsigned char)(rand() >> 4);
}
