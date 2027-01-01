#pragma once

#include "frame.h"
#include <glib.h>
#include <string.h>

// Keep the top row of the general browser outside the web content. The
// standalone tools still own their full 240 x 320 surface.
enum { BROWSER_BAR = 16, BROWSER_COLS = 38 };

// WebKit supplies canonical document URLs. Only the built-in start page
// uses about:blank. Never show credentials, paths or queries in this strip.
static inline bool browser_address(const char *uri, char *label)
{
    if (!uri) return false;
    if (!strcmp(uri, "about:blank")) {
        if (label) strcpy(label, "BROWSER");
        return true;
    }
    if (!g_str_has_prefix(uri, "https://") || strpbrk(uri, "\\ \r\n\t")) return false;
    g_autoptr(GUri) url = g_uri_parse(uri, G_URI_FLAGS_ENCODED, NULL);
    if (!url || g_uri_get_userinfo(url)) return false;
    const char *host = g_uri_get_host(url);
    if (!host || !*host) return false;
    for (const char *p = host; *p; ++p)
        if (!g_ascii_isalnum(*p) && !strchr(".-:", *p)) return false;
    if (label) {
        int port = g_uri_get_port(url);
        g_autofree char *authority = strchr(host, ':') ?
            g_strdup_printf("[%s]", host) : g_strdup(host);
        g_autofree char *text = port >= 0 && port != 443 ?
            g_strdup_printf("%s:%d", authority, port) : g_strdup(authority);
        size_t n = strlen(text);
        if (n <= BROWSER_COLS) strcpy(label, text);
        else {
            // Preserve the right-hand end of long domain names.
            strcpy(label, "...");
            strcpy(label + 3, text + n - (BROWSER_COLS - 3));
        }
    }
    return true;
}

static inline void browser_bar(uint16_t *pixels, const char *label)
{
    // Five columns per glyph, top bit at y=0. Domain labels are ASCII,
    // including the xn-- encoding of international names.
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.:-[]";
    static const uint8_t glyphs[][5] = {
        {126,9,9,9,126}, {127,73,73,73,54}, {62,65,65,65,34}, {127,65,65,34,28},
        {127,73,73,73,65}, {127,9,9,9,1}, {62,65,73,73,122}, {127,8,8,8,127},
        {65,65,127,65,65}, {32,64,65,63,1}, {127,8,20,34,65}, {127,64,64,64,64},
        {127,2,12,2,127}, {127,4,8,16,127}, {62,65,65,65,62}, {127,9,9,9,6},
        {62,65,81,33,94}, {127,9,25,41,70}, {38,73,73,73,50}, {1,1,127,1,1},
        {63,64,64,64,63}, {31,32,64,32,31}, {127,32,24,32,127}, {99,20,8,20,99},
        {3,4,120,4,3}, {97,81,73,69,67},
        {62,81,73,69,62}, {0,66,127,64,0}, {66,97,81,73,70}, {34,65,73,73,54},
        {24,20,18,127,16}, {39,69,69,69,57}, {60,74,73,73,48}, {1,113,9,5,3},
        {54,73,73,73,54}, {6,73,73,41,30},
        {0,96,96,0,0}, {0,54,54,0,0}, {8,8,8,8,8}, {0,127,65,65,0}, {0,65,65,127,0}
    };
    _Static_assert(G_N_ELEMENTS(glyphs) == sizeof(alphabet) - 1, "browser glyphs");
    memset(pixels, 0, BROWSER_BAR * WEB_WIDTH * sizeof(*pixels));
    for (unsigned i = 0; i < BROWSER_COLS && label[i]; ++i) {
        const char *g = strchr(alphabet, g_ascii_toupper(label[i]));
        if (!g) continue;
        for (unsigned x = 0; x < 5; ++x)
            for (unsigned y = 0; y < 7; ++y)
                if (glyphs[g - alphabet][x] & (1u << y))
                    pixels[(4 + y) * WEB_WIDTH + 6 + i*6 + x] = 0xffff;
    }
    for (unsigned x = 0; x < WEB_WIDTH; ++x)
        pixels[(BROWSER_BAR - 1) * WEB_WIDTH + x] = 0x4208;
}

// Only touch native chrome. Never relabel a previous site's pixels on
// navigation commit while the first buffer from the new page is pending.
static inline bool browser_progress(uint16_t *pixels, bool loading, double fraction)
{
    uint16_t *line = pixels + (BROWSER_BAR - 1) * WEB_WIDTH;
    unsigned width = !loading ? 0 : fraction >= 1 ? WEB_WIDTH :
                     fraction > 0.02 ? (unsigned)(fraction * WEB_WIDTH) : 5;
    bool changed = false;
    for (unsigned x = 0; x < WEB_WIDTH; x++) {
        uint16_t colour = x < width ? 0x37e9 : 0x4208;
        changed |= line[x] != colour;
        line[x] = colour;
    }
    return changed;
}
