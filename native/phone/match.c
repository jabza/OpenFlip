// Names and numbers as a keypad sees them. No Linux or bus calls, so the phone
// service, the shell, the PC build and the browser all use this file.
#include "phone.h"
#include <stdio.h>
#include <string.h>

// Next character as a small letter without its accent, or a digit. Everything
// that parts words is a space. Other scripts keep their code point. 0 ends.
static int letter(const char **text)
{
    static const char latin[] = // U+00C0 to U+017F
        "aaaaaaaceeeeiiiidnooooo ouuuuyts" "aaaaaaaceeeeiiiidnooooo ouuuuyty"
        "aaaaaaccccccccddddeeeeeeeeeegggg" "gggghhhhiiiiiiiiiiiijjkkklllllll"
        "lllnnnnnnnnnoooooooorrrrrrssssss" "ssttttttuuuuuuuuuuuuwwyyyzzzzzzs";
    _Static_assert(sizeof latin == 0x180 - 0xc0 + 1, "one letter for each code");
    const unsigned char *s = (const unsigned char *)*text;
    int c;
    do {
        c = *s;
        if (!c) break;
        ++s;
        if (c < 0x80) continue;
        int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : 1;
        c &= 0x3f >> more;
        for (; more && (*s & 0xc0) == 0x80; --more) c = c << 6 | (*s++ & 0x3f);
        if (more) c = ' '; // Damaged.
    } while (c >= 0x300 && c < 0x370); // An accent of its own. Skip it.
    *text = (const char *)s;
    if (c >= 0xc0 && c < 0x180) return latin[c - 0xc0];
    if (c >= 0x218 && c < 0x21c) return c < 0x21a ? 's' : 't'; // Romanian
    if (c >= 'A' && c <= 'Z') return c + 'a' - 'A';
    return !c || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c > 0xff ? c : ' ';
}

static int key(int c)
{
    return c >= 'a' && c <= 'z' ? "22233344455566677778889999"[c - 'a'] : c;
}

// How often to tap it for this letter, as in a text
static int taps(int c) { return c >= 'a' && c <= 'z' ? "12312312312312312341231234"[c - 'a'] - '0' : 1; }

// Spaces and punctuation need no key, so 627 finds O'Brien, and 0 is one of them. Returns what follows in the name, or
// NULL if it begins with something else. `last` is where the last letter starts in the digits.
static const char *begins(const char *digits, const char *name, bool tapped, const char **last)
{
    while (*digits) {
        int c = letter(&name);
        if (!c) return digits[strspn(digits, "0")] ? NULL : name;
        if (c == ' ' && *digits != '0') continue;
        *last = digits;
        if (c == ' ') ++digits;
        else for (int n = tapped ? taps(c) : 1; n && *digits; --n) if (key(c) != *digits++) return NULL;
    }
    return name;
}

// The first word that begins so, and the end of what the digits stand for. They are one press for each letter. If no
// word fits that, they are as many as it takes to reach the letter.
static const char *word_of(const char *digits, const char *name, const char **end, const char **last)
{
    for (int tapped = 0; tapped < 2; ++tapped) {
        int previous = ' ', c;
        for (const char *word = name, *next = name; (c = letter(&next)); word = next) {
            if (previous == ' ' && c != ' ' && (*end = begins(digits, word, tapped, last))) return word;
            previous = c;
        }
    }
    return NULL;
}

static bool dialled(char c) { return (c >= '0' && c <= '9') || (c && strchr("+*#", c)); }

bool phone_matches(const char *digits, const char *name, const char *number)
{
    if (!digits || !*digits) return true;
    const char *end, *last;
    if (word_of(digits, name, &end, &last)) return true;
    for (; *number; ++number) {
        const char *d = digits, *n = number;
        for (; *d && *n && (*n == *d || !dialled(*n)); ++n) d += *n == *d;
        if (!*d) return true;
    }
    return false;
}

void phone_matched(const char *digits, const char *name, char out[PHONE_NAME])
{
    const char *end, *last, *word = word_of(digits, name, &end, &last);
    snprintf(out, PHONE_NAME, "%.*s", word ? (int)(end - word) : PHONE_NAME, word ? word : digits);
}

void phone_unmatch(char *digits, const char *name)
{
    size_t n = strlen(digits);
    const char *end, *last;
    if (n) digits[word_of(digits, name, &end, &last) ? (size_t)(last - digits) : n - 1] = 0;
}

// Strips punctuation and the "+" or "00" of an international number.
struct number { char digits[PHONE_NUMBER]; int length; bool international, name; };
static struct number reduce(const char *text)
{
    struct number n = {0};
    for (; *text && n.length < PHONE_NUMBER - 1; ++text) {
        if (strchr(" -./()", *text)) continue;
        if (*text == '+' && !n.length) { n.international = true; continue; }
        if (*text < '0' || *text > '9') n.name = true; // A sender such as O2, or *100#.
        n.digits[n.length++] = *text;
        if (n.length == 2 && !strcmp(n.digits, "00") && !n.international) {
            n.international = true;
            memset(n.digits, 0, 2);
            n.length = 0;
        }
    }
    return n;
}

static bool ends(const struct number *full, const char *local)
{
    int length = strlen(local), extra = full->length - length;
    // Networks leave out the plus at times. Ask for more digits in that case,
    // or two short local numbers would pass for the same one.
    return extra >= 1 && extra <= 3 && length >= (full->international ? 6 : 8) &&
           !strcmp(full->digits + extra, local);
}

bool phone_same_number(const char *a, const char *b)
{
    struct number x = reduce(a), y = reduce(b);
    if (!x.length || !y.length) return false;
    if (!strcmp(x.digits, y.digits)) return true;
    if (x.name || y.name) return false;
    if (x.international && y.international) return false;
    bool first = x.international || (!y.international && x.length > y.length);
    const struct number *full = first ? &x : &y, *local = first ? &y : &x;
    if (*full->digits == '0' && !full->international) return false;
    return ends(full, local->digits) || (*local->digits == '0' && ends(full, local->digits + 1));
}

// British numbers have ten digits after the 0 or +44.
void phone_spaced(const char *number, bool british, char out[PHONE_NUMBER])
{
    struct number n = reduce(number);
    const char *d = n.digits, *front = "";
    bool own = british && !n.international && n.length == 11 && *d == '0';
    bool abroad = n.international && n.length == 12 && !strncmp(d, "44", 2), american = n.international && n.length == 11 && *d == '1';
    snprintf(out, PHONE_NUMBER, "%s", number);
    if (n.name || strchr(number, ' ') || !(own || abroad || american)) return;
    d += abroad ? 2 : 1;
    front = own ? "0" : abroad ? "+44 " : "+1 ";
    if (!american && *d == '2') snprintf(out, PHONE_NUMBER, "%s%.2s %.4s %s", front, d, d + 2, d + 6);
    else if (american || strchr("389", *d) || (*d == '1' && (d[1] == '1' || d[2] == '1')))
        snprintf(out, PHONE_NUMBER, "%s%.3s %.3s %s", front, d, d + 3, d + 6);
    else snprintf(out, PHONE_NUMBER, "%s%.4s %s", front, d, d + 4);
}

bool phone_dialable(const char *number, char clean[PHONE_NUMBER])
{
    int n = 0;
    for (; *number && n < PHONE_NUMBER; ++number) {
        if (strchr(" -./()", *number)) continue;
        if (!dialled(*number) || (*number == '+' && n)) return false;
        clean[n++] = *number;
    }
    if (n == PHONE_NUMBER) return false;
    clean[n] = 0;
    // A closing # makes it a request to the network instead of a call.
    return n > (*clean == '+') && clean[n - 1] != '#';
}

int phone_letter(const char *text) { return letter(&text); }
int phone_letter_key(int letter) { return key(letter); }

int phone_name_order(const char *a, const char *b)
{
    const char *x = a, *y = b;
    int c, d;
    do {
        c = letter(&x);
        d = letter(&y);
    } while (c == d && c);
    return c != d ? c - d : strcmp(a, b);
}
