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
static const char *const text_names[] = {
#define X(name, size) #name,
    TEXTS(X)
#undef X
};
#define X(name, size) _Static_assert(size < TEXT_SIZE, #name);
TEXTS(X)
#undef X
static int values[SETTING_COUNT];
static char texts[TEXT_COUNT][TEXT_SIZE];
static bool loaded;
static void (*listener)(enum setting id, int value);
bool settings_loading;
enum { FILE_SIZE = 1400 };

static void defaults(void)
{
    for (int i = 0; i < SETTING_COUNT; ++i) values[i] = table[i].first;
    memset(texts, 0, sizeof texts);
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
    for (int i = 0; i < TEXT_COUNT; ++i)
        if (*texts[i]) n += snprintf(text + n, sizeof text - n, "%s=%s\n", text_names[i], texts[i]);
    store_save("settings", text, n);
}

const char *setting_text(enum setting_text id)
{
    if (!loaded) defaults();
    return texts[id];
}

void setting_text_set(enum setting_text id, const char *text)
{
    if (strchr(text, '\n') || !strcmp(setting_text(id), text)) return;
    snprintf(texts[id], sizeof texts[id], "%s", text);
    save();
}

void setting_set(enum setting id, int value)
{
    value = clamp(id, value);
    if (setting(id) == value) return;
    values[id] = value;
    save();
    if (listener) listener(id, value);
}

static void tell_all(void)
{
    settings_loading = true;
    for (int i = 0; listener && i < SETTING_COUNT; ++i) listener(i, values[i]);
    settings_loading = false;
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
        for (int i = 0; i < TEXT_COUNT; ++i)
            if (!strcmp(text_names[i], line)) snprintf(texts[i], sizeof texts[i], "%s", value);
        long number = strtol(value, &end, 10);
        if (end == value || *end) continue;
        int id = setting_find(line);
        if (id >= 0) values[id] = clamp(id, number);
    }
    tell_all();
}

void settings_reset(void)
{
    defaults();
    save();
    tell_all();
}

void settings_listen(void (*changed)(enum setting id, int value)) { listener = changed; }
