// Looks up an operator in the provider list that Buildroot installs. It's an XML
// file of plain data with one tag on each line.
#define _POSIX_C_SOURCE 200809L
#include "service.h"
#include <stdio.h>
#include <stdlib.h>

#ifndef PHONE_PROVIDERS
#define PHONE_PROVIDERS "/usr/share/mobile-broadband-provider-info/serviceproviders.xml"
#endif

// Only &amp; occurs in it.
static void unescape(char *s)
{
    for (char *p; (p = strstr(s, "&amp;")); s = p + 1) memmove(p + 1, p + 5, strlen(p + 5) + 1);
}

static bool attribute(const char *tag, const char *name, char *out, size_t size)
{
    char key[16];
    int n = snprintf(key, sizeof key, " %s=\"", name);
    const char *p = strstr(tag, key), *end = p ? strchr(p + n, '"') : NULL;
    if (!end || (size_t)(end - p - n) >= size) return false;
    memcpy(out, p + n, (size_t)(end - p - n));
    out[end - p - n] = 0;
    unescape(out);
    return true;
}

static bool is_operator(const char *tag, const char *code)
{
    char country[4], network[4];
    return attribute(tag, "mcc", country, sizeof country) && attribute(tag, "mnc", network, sizeof network) &&
           strlen(country) == 3 && !strncmp(code, country, 3) && !strcmp(code + 3, network);
}

bool provider_apn(const char *code, int n, struct apn *out)
{
    FILE *f = strlen(code) >= 5 ? fopen(PHONE_PROVIDERS, "re") : NULL;
    if (!f) return false;
    char *line = NULL, text[sizeof out->user];
    size_t room = 0;
    bool ours = false, inside = false, internet = false, found = false;
    while (!found && getline(&line, &room, f) > 0) {
        const char *tag = strchr(line, '<');
        if (!tag) continue;
        if (!strncmp(tag, "<gsm", 4)) ours = false;
        else if (!strncmp(tag, "<network-id", 11)) ours |= is_operator(tag, code);
        else if (ours && !strncmp(tag, "<apn", 4)) {
            memset(out, 0, sizeof *out);
            inside = attribute(tag, "value", out->name, sizeof out->name);
            internet = false;
        } else if (!inside) continue;
        else if (strstr(tag, "<usage type=\"internet\"")) internet = true;
        else if (sscanf(tag, "<username>%64[^<]", text) == 1) strcpy(out->user, text);
        else if (sscanf(tag, "<password>%64[^<]", text) == 1) strcpy(out->password, text);
        else if (!strncmp(tag, "</apn", 5)) {
            found = internet && !n--;
            inside = false;
        }
    }
    free(line);
    fclose(f);
    unescape(out->user);
    unescape(out->password);
    return found;
}
