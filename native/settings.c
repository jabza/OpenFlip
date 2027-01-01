#include "settings.h"
#include "platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct { const char *name; int first, low, high; } table[] = {
#define X(name, first, low, high) { #name, first, low, high },
    SETTINGS(X)
#undef X
};
static int values[SETTING_COUNT];
static bool loaded;
static void (*listener)(enum setting id, int value);
enum { FILE_SIZE = 1400 };

static void defaults(void)
{
    for (int i = 0; i < SETTING_COUNT; ++i) values[i] = table[i].first;
    loaded = true;
}

static int clamp(int id, long value)
{
    return value < table[id].low ? table[id].low : value > table[id].high ? table[id].high : (int)value;
}

int setting(enum setting id)
{
    if (!loaded) defaults();
    return values[id];
}

int setting_find(const char *name)
{
    for (int i = 0; i < SETTING_COUNT; ++i)
        if (!strcmp(table[i].name, name)) return i;
    return -1;
}

static void save(void)
{
    // Write only what differs, so that a better default reaches old phones.
    char text[FILE_SIZE];
    int n = 0;
    for (int i = 0; i < SETTING_COUNT; ++i)
        if (values[i] != table[i].first)
            n += snprintf(text + n, sizeof text - n, "%s=%d\n", table[i].name, values[i]);
    store_save("settings", text, n);
}

void setting_set(enum setting id, int value)
{
    value = clamp(id, value);
    if (setting(id) == value) return;
    values[id] = value;
    save();
    if (listener) listener(id, value);
}

void settings_load(void)
{
    defaults();
    char text[FILE_SIZE + 1];
    int n = store_load("settings", text, FILE_SIZE);
    if (n < 0) n = 0;
    text[n] = 0;
    for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
        char *value = strchr(line, '='), *end;
        if (!value) continue;
        *value++ = 0;
        long number = strtol(value, &end, 10);
        if (end == value || *end) continue;
        int id = setting_find(line);
        if (id >= 0) values[id] = clamp(id, number);
    }
    for (int i = 0; listener && i < SETTING_COUNT; ++i) listener(i, values[i]);
}

void settings_reset(void)
{
    defaults();
    save();
    for (int i = 0; listener && i < SETTING_COUNT; ++i) listener(i, values[i]);
}

void settings_listen(void (*changed)(enum setting id, int value)) { listener = changed; }
