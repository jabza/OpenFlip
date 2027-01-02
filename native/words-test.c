#include "test.h"
#include "platform.h"
#include "words.h"
#include <string.h>

static const char *match(const char *digits, int i)
{
    static char out[WORD_SIZE];
    return words_match(digits, i, out, sizeof out) ? out : "";
}

static bool offers(const char *digits, const char *word)
{
    for (int i = 0; *match(digits, i); ++i) if (!strcmp(match(digits, i), word)) return true;
    return false;
}

void words_test(void)
{
    char file[200];
    store_save("words", "", 0);
    CHECK(!strcmp(match("4663", 0), "good") && !strcmp(match("4663", 1), "home"));
    CHECK(!strcmp(match("4", 0), "I") && !strcmp(match("2", 0), "a") && !strcmp(match("843", 0), "the"));
    CHECK(!strcmp(match("36618", 0), "don't") && !strcmp(match("416", 0), "I'm") && offers("2233", "café"));
    CHECK(offers("46", "going") && offers("66844", "nothing") && !offers("6684463", "nothing"));
    CHECK(offers("68617", "mum's") && offers("4663617", "honda's") == offers("46632", "honda"));
    // Nothing for other characters, no keys, too many of them or a small buffer
    CHECK(!*match("", 0) && !*match("40", 0) && !*match("4a", 0) && !*match("4663", -1) && !*match("4663", 99));
    CHECK(!*match("99999", 0) && !*match("222222222222222222222222", 0));
    char small[4];
    CHECK(!words_match("4663", 0, small, sizeof small) && !*small);
    // Chosen once, it comes first from then on. The first choice needs no note.
    words_learn("good");
    CHECK(words_due(0) == APP_IDLE);
    words_learn("gone");
    CHECK(!strcmp(match("4663", 0), "gone") && !strcmp(match("4663", 1), "good"));
    words_learn("Home"); // At the start of a sentence
    CHECK(!strcmp(match("4663", 0), "home") && !strcmp(match("4663", 1), "gone"));
    // A new one is offered in full, and before longer ones from the list.
    CHECK(!*match("2538463", 0));
    words_learn("Aletine");
    words_learn("Zoë");
    CHECK(!strcmp(match("2538463", 0), "Aletine") && !strcmp(match("25384", 0), "Aletine") && offers("963", "Zoë"));
    words_learn("a");
    words_learn("1234");
    words_learn("two words");
    words_learn("--");
    words_learn("half\xc3");
    CHECK(words_due(1000) == 1000);
    words_tick(1000);
    CHECK(words_due(1000) == 6000 && !store_load("words", file, sizeof file));
    words_tick(6000);
    int n = store_load("words", file, sizeof file);
    CHECK(n > 0 && words_due(6000) == APP_IDLE);
    CHECK(!strncmp(file, "Zoë\nAletine\nhome\ngone\n", (size_t)n));
    // The list is in the order of the keys, or some words could never be found.
    int words = 0;
    for (const char *p = words_en; p < words_en + words_en_size; ++words) {
        char word[WORD_SIZE], keys[WORD_KEYS + 1] = "";
        size_t size = 0;
        while ((unsigned char)p[size] >= 0x80 || p[size] == '\'' || p[size] == '-' || (p[size] >= 'A' && p[size] <= 'Z') ||
               (p[size] >= 'a' && p[size] <= 'z')) ++size;
        CHECK(size && size < sizeof word);
        memcpy(word, p, size);
        word[size] = 0;
        p += size + 1;
        if (words % 97) continue;
        CHECK(words_keys(word, keys));
        bool seen = false;
        for (int i = 0; i < 24 && !seen; ++i) seen = !strcmp(match(keys, i), word);
        CHECK(seen);
    }
    CHECK(words > 50000);
}
