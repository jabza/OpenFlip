#include "words.h"
#include "app.h"
#include "platform.h"
#include "text.h"
#include <string.h>

enum { FOUND = 24, LEARNED = 400, SAVE_AFTER = 5000 };

static char learned[LEARNED][WORD_SIZE]; // The last one chosen comes first.
static int learned_count;
static char file[LEARNED*WORD_SIZE];
static bool loaded, unsaved;
static int64_t save_at;

// What matches the keys in hand
static char asked[WORD_KEYS + 1], found[FOUND][WORD_SIZE];
static int found_count;

// The key of the letter at *p, which then points behind it. 0 if it's none.
static char key_of(const char **p)
{
    static const char plain[] = "22233344455566677778889999";
    static const char accented[] = "2222222233334444366666606888899722222222333344443666666068888999";
    unsigned char c = (unsigned char)**p, next = c ? (unsigned char)(*p)[1] : 0;
    char key = (c | 0x20) >= 'a' && (c | 0x20) <= 'z' ? plain[(c | 0x20) - 'a'] : c == '\'' || c == '-' ? '1' : 0;
    if (c == 0xc3 && (next & 0xc0) == 0x80) {
        key = accented[next & 0x3f];
        if (key == '0') key = 0;
        else ++*p;
    }
    if (key) ++*p;
    return key;
}

static bool is_end(char c) { return (unsigned char)c < 0x80 && c != '\'' && c != '-' && !((c | 0x20) >= 'a' && (c | 0x20) <= 'z'); }

// Below 0 if the word comes before those that start with these keys, 0 if it's
// one of them. Then *end is behind the last letter that was compared.
static int compare(const char *word, const char *digits, const char **end)
{
    for (; *digits; ++digits) {
        char key = key_of(&word);
        if (key != *digits) return key < *digits ? -1 : 1;
    }
    *end = word;
    return 0;
}

// The first word that starts with these keys, or the first one behind them.
static int find(const char *digits, bool behind)
{
    int low = 0, high = words_en_size;
    const char *end;
    while (low < high) {
        int middle = low + (high - low)/2;
        while (middle > low && !is_end(words_en[middle - 1])) --middle;
        int order = compare(words_en + middle, digits, &end);
        if (order < 0 || (behind && !order)) {
            low = middle;
            while (!is_end(words_en[low])) ++low;
            ++low;
        } else high = middle;
    }
    return low;
}

static int length(const char *word)
{
    int n = 0;
    while (!is_end(word[n])) ++n;
    return n;
}

static void add(const char *word, int n, const char *more)
{
    char text[WORD_SIZE];
    if (found_count == FOUND || n + (int)strlen(more) >= WORD_SIZE) return;
    memcpy(text, word, (size_t)n);
    strcpy(text + n, more);
    for (int i = 0; i < found_count; ++i) if (!strcmp(found[i], text)) return;
    strcpy(found[found_count++], text);
}

static void add_learned(const char *digits, bool whole)
{
    const char *end;
    for (int i = 0; i < learned_count; ++i)
        if (!compare(learned[i], digits, &end) && !*end == whole) add(learned[i], (int)strlen(learned[i]), "");
}

// Those of just this length, which are the first ones in the list.
static int add_whole(const char *digits, const char *more, int from, int to)
{
    const char *end;
    while (from < to && !compare(words_en + from, digits, &end) && is_end(*end)) {
        int n = length(words_en + from);
        add(words_en + from, n, more);
        from += n + 1;
    }
    return from;
}

// The most common ones between two places.
static void add_longer(int from, int to)
{
    struct { int at, size; char rank; } best[FOUND];
    int count = 0, room = FOUND - found_count;
    while (from < to) {
        int n = length(words_en + from), i = count;
        char rank = words_en[from + n];
        if (count < room || (count && rank > best[count - 1].rank)) {
            if (count < room) ++count;
            else --i;
            for (; i && best[i - 1].rank < rank; --i) best[i] = best[i - 1];
            best[i].at = from;
            best[i].size = n;
            best[i].rank = rank;
        }
        from += n + 1;
    }
    for (int i = 0; i < count; ++i) add(words_en + best[i].at, best[i].size, "");
}

static void load(void)
{
    if (loaded) return;
    loaded = true;
    int size = store_load("words", file, sizeof file);
    for (int at = 0; at < size && learned_count < LEARNED;) {
        const char *word = file + at, *line = memchr(word, '\n', (size_t)(size - at));
        int n = line ? (int)(line - word) : size - at;
        if (n > 0 && n < WORD_SIZE) {
            char *out = learned[learned_count];
            memcpy(out, word, (size_t)n);
            out[n] = 0;
            char digits[WORD_KEYS + 1];
            if (words_keys(out, digits)) ++learned_count;
        }
        at += n + 1;
    }
}

static void look_up(const char *digits)
{
    size_t n = strlen(digits);
    strcpy(asked, digits);
    found_count = 0;
    int from = find(digits, false), to = find(digits, true);
    add_learned(digits, true);
    from = add_whole(digits, "", from, to);
    // The list has few words with 's. They are made from the others.
    if (n > 3 && !strcmp(digits + n - 2, "17")) {
        char stem[WORD_KEYS + 1];
        memcpy(stem, digits, n - 2);
        stem[n - 2] = 0;
        add_whole(stem, "'s", find(stem, false), words_en_size);
    }
    add_learned(digits, false);
    add_longer(from, to);
}

bool words_match(const char *digits, int i, char *out, size_t size)
{
    size_t n = strlen(digits);
    if (size) *out = 0;
    if (!n || n > WORD_KEYS || strspn(digits, "123456789") != n || i < 0) return false;
    load();
    if (strcmp(asked, digits)) look_up(digits);
    if (i >= found_count || strlen(found[i]) >= size) return false;
    strcpy(out, found[i]);
    return true;
}

static bool same_word(const char *a, const char *b)
{
    for (; *a && *b; ++a, ++b) {
        bool letter = (*a | 0x20) >= 'a' && (*a | 0x20) <= 'z';
        bool accent = (unsigned char)*a >= 0x80 && (unsigned char)*b >= 0x80;
        if (*a != *b && ((!letter && !accent) || (*a | 0x20) != (*b | 0x20))) return false;
    }
    return *a == *b;
}

bool words_keys(const char *word, char out[WORD_KEYS + 1])
{
    int n = 0;
    const char *p = word;
    while (n < WORD_KEYS && (out[n] = key_of(&p))) ++n;
    out[n] = 0;
    return n && !*p && p - word < WORD_SIZE;
}

void words_learn(const char *word)
{
    char digits[WORD_KEYS + 1], text[WORD_SIZE];
    if (!words_keys(word, digits) || !digits[1] || !digits[strspn(digits, "1")]) return;
    if (words_match(digits, 0, text, sizeof text) && same_word(text, word)) return;
    // A capital may only come from the start of a sentence. The list knows better.
    COPY(text, word);
    for (int i = 0; i < found_count; ++i)
        if (!strcmp(found[i], word)) break;
        else if (same_word(found[i], word)) {
            COPY(text, found[i]);
            break;
        }
    int at = 0;
    while (at < learned_count && !same_word(learned[at], text)) ++at;
    if (at == learned_count && learned_count < LEARNED) ++learned_count;
    if (at == LEARNED) --at;
    memmove(learned + 1, learned, (size_t)at * sizeof *learned);
    COPY(learned[0], text);
    *asked = 0;
    unsaved = true;
    save_at = 0;
}

void words_tick(int64_t now)
{
    if (!unsaved) return;
    if (!save_at) save_at = now + SAVE_AFTER;
    if (now < save_at) return;
    int size = 0;
    for (int i = 0; i < learned_count; ++i) {
        int n = (int)strlen(learned[i]);
        memcpy(file + size, learned[i], (size_t)n);
        size += n;
        file[size++] = '\n';
    }
    store_save("words", file, size);
    unsaved = false;
}

int64_t words_due(int64_t now) { return !unsaved ? APP_IDLE : save_at ? save_at : now; }
