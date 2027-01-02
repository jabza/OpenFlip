#include "lang.h"
#include "lang-words.h"
#include <string.h>

static const struct language *own = languages;

// The text alone. A frame shows only a few that have a hint.
static const char *without(const char *english, size_t n)
{
    static char plain[4][24];
    static int turn;
    char *out = plain[turn++ & 3];
    if (n >= sizeof *plain) n = sizeof *plain - 1;
    memcpy(out, english, n);
    out[n] = 0;
    return out;
}

const char *T(const char *english)
{
    if (!english || !*english) return english;
    const char *hint = strchr(english, '|');
    if (!own->words && !hint) return english;
    for (int low = 0, high = lang_words; low < high;) {
        int middle = (low + high) / 2, order = strcmp(english, lang_keys[middle]);
        if (!order && own->words && own->words[middle]) return own->words[middle];
        if (!order && hint) return without(english, (size_t)(hint - english));
        if (!order) break;
        if (order < 0) high = middle;
        else low = middle + 1;
    }
    return english; // Also the owner's own words, even with a | in them
}

int lang_count(void) { return language_count; }
int lang_number(int i) { return languages[i].number; }
const char *lang_name(int i) { return languages[i].name; }
const char *lang_code(void) { return own->code; }
void lang_use(int number)
{
    own = languages;
    for (int i = 0; i < language_count; ++i) if (languages[i].number == number) own = &languages[i];
}

int lang_of_country(int country)
{
    static const struct { short country; char code[3]; } first[] = {
        { 262, "de" }, { 232, "de" }, { 228, "de" }, { 295, "de" },
        { 214, "es" }, { 334, "es" }, { 722, "es" }, { 730, "es" }, { 732, "es" }, { 716, "es" }, { 748, "es" },
        { 208, "fr" }, { 340, "fr" }, { 647, "fr" }, { 222, "it" }, { 204, "nl" }, { 260, "pl" },
        { 268, "pt" }, { 724, "pt" },
    };
    for (size_t i = 0; i < sizeof first / sizeof *first; ++i)
        for (int k = 0; k < language_count && first[i].country == country; ++k)
            if (!strcmp(languages[k].code, first[i].code)) return languages[k].number;
    return -1;
}
