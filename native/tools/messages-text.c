// What a text costs to send, and how it reads in fonts without emoji.
#include "messages.h"
#include <string.h>

enum { JOINER = 0x200d, DAMAGED = 0xfffd, EMOJI = 0x2600 };

// The character at s, which is also copied to c. 0 at the end.
static int letter(const char *s, char c[5])
{
    unsigned char lead = (unsigned char)*s;
    int size = lead < 0xc0 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4, n = 1;
    int code = size == 1 ? lead : lead & 0x7f >> size;
    while (n < size && (s[n] & 0xc0) == 0x80) code = code << 6 | (s[n++] & 0x3f);
    memcpy(c, s, n);
    c[n] = 0;
    return n < size || (lead >= 0x80 && lead < 0xc0) ? DAMAGED : code;
}

// How many places it takes in the 7-bit alphabet of GSM, or 0 if it has none.
// One that isn't there makes the whole text use the larger 16-bit alphabet.
static int places(const char *c)
{
    static const char one[] =
        "@£$¥èéùìòÇ\nØø\rÅåΔ_ΦΓΛΩΠΨΣΘΞÆæßÉ !\"#¤%&'()*+,-./0123456789:;<=>?¡"
        "ABCDEFGHIJKLMNOPQRSTUVWXYZÄÖÑÜ§¿abcdefghijklmnopqrstuvwxyzäöñüà";
    return strstr(one, c) ? 1 : strstr("^{}\\[~]|€", c) ? 2 : 0;
}

struct sms_size sms_size(const char *text)
{
    char c[5];
    bool small = true;
    for (const char *s = text; letter(s, c); s += strlen(c)) small &= places(c) > 0;
    int single = small ? 160 : 70, joined = small ? 153 : 67, all = 0;
    struct sms_size last = { .room = joined, .parts = 1 };
    for (const char *s = text; letter(s, c); s += strlen(c)) {
        int n = small ? places(c) : strlen(c) == 4 ? 2 : 1;
        // A sign that takes two places is never divided between two texts.
        if (last.used + n > joined) {
            ++last.parts;
            last.used = 0;
        }
        last.used += n;
        all += n;
    }
    return all > single ? last : (struct sms_size){ all, single, 1 };
}

void readable(char *text)
{
    // The most common emoji as people typed them before. Any other one shows as
    // a box, and only one, without the skin tone and whatever is joined to it.
    static const struct { int first, last; const char *as; } table[] = {
        { 0x01, 0x09, " " }, { 0x0b, 0x1f, "" }, { 0x7f, 0x9f, "" }, { 0x300, 0x36f, "" },
        { 0x2000, 0x200a, " " }, { 0x200b, 0x200f, "" }, { 0x2010, 0x2011, "-" }, { 0x202a, 0x202e, "" },
        { 0x202f, 0x202f, " " }, { 0x2060, 0x206f, "" }, { 0x20e3, 0x20e3, "" }, { 0xfe00, 0xfe0f, "" },
        { 0x1f3fb, 0x1f3ff, "" }, { DAMAGED, DAMAGED, "?" },
        { 0x263a, 0x263a, ":)" }, { 0x2764, 0x2764, "<3" }, { 0x1f44d, 0x1f44d, "+1" }, { 0x1f495, 0x1f49c, "<3" },
        { 0x1f600, 0x1f601, ":D" }, { 0x1f602, 0x1f602, ":'D" }, { 0x1f603, 0x1f606, ":D" }, { 0x1f609, 0x1f609, ";)" },
        { 0x1f60a, 0x1f60a, ":)" }, { 0x1f618, 0x1f618, ":*" }, { 0x1f622, 0x1f622, ":'(" }, { 0x1f62d, 0x1f62d, ":'(" },
        { 0x1f641, 0x1f641, ":(" }, { 0x1f642, 0x1f642, ":)" }, { 0x1f923, 0x1f923, ":'D" }
    };
    char c[5], *out = text;
    int code = 0;
    for (const char *s = text; *s;) {
        bool joined = code == JOINER;
        code = letter(s, c);
        s += strlen(c);
        if (joined && code >= EMOJI) continue;
        for (size_t i = 0; i < sizeof table / sizeof *table; ++i)
            if (code >= table[i].first && code <= table[i].last) strcpy(c, table[i].as);
        size_t n = strlen(c);
        memcpy(out, c, n);
        out += n;
    }
    *out = 0;
}
