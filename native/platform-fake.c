#define _POSIX_C_SOURCE 200809L
// Nothing is saved, played or woken. For the PC build and the simulator.
#include "platform.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

// The simulator keeps files in the browser and has time zones of its own.
void (*fake_saved)(const char *name, const void *data, int size);
__attribute__((weak)) void fake_zone(const char *name) { (void)name; }

static struct file { char name[24]; void *data; int size; } files[16];

static struct file *find(const char *name)
{
    for (int i = 0; i < 16; ++i)
        if (files[i].data && !strcmp(files[i].name, name)) return &files[i];
    return NULL;
}

int store_load(const char *name, void *data, int size)
{
    struct file *f = find(name);
    if (!f || f->size > size) return -1;
    memcpy(data, f->data, f->size);
    return f->size;
}

bool store_save(const char *name, const void *data, int size)
{
    struct file *f = find(name);
    for (int i = 0; i < 16 && !f; ++i)
        if (!files[i].data) f = &files[i];
    if (!f || strlen(name) >= sizeof f->name) return false;
    void *copy = malloc(size ? size : 1);
    if (!copy) return false;
    memcpy(copy, data, size);
    free(f->data);
    strcpy(f->name, name);
    f->data = copy;
    f->size = size;
    if (fake_saved) fake_saved(name, data, size);
    return true;
}

// Scripts set the time, so that pictures and tests don't depend on the date.
int64_t fake_wall_offset;
int64_t wall_clock(int64_t now)
{
    return fake_wall_offset ? now + fake_wall_offset : (int64_t)time(NULL) * 1000;
}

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
int64_t fake_wake;
void alert_play(enum alert alert) 
{
    if (alert < fake_alert) return;
    fake_alert = alert;
    ++fake_plays;
}
void alert_stop(void) { fake_alert = ALERT_NONE; }
bool fake_torch;
void torch_set(bool on) { fake_torch = on; }
bool fake_placed;
struct position fake_place;
bool place_get(struct position *out)
{
    if (fake_placed) *out = fake_place;
    return fake_placed;
}
void wake_at(int64_t wall_ms) { fake_wake = wall_ms; }

void random_bytes(void *out, int size)
{
    for (unsigned char *p = out; size--; ++p) *p = (unsigned char)(rand() >> 4);
}
