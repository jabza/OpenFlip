// Which requests of a page are ads, trackers or known malware. The table comes
// from scripts/web-blocklist.py, which compiles uBlock Origin's lists. It stays a
// file that the kernel maps, so the phone keeps only the parts it touches.
//
//   head     "OFBLOCK2", number of names, of filters and of things to hide, bytes of
//            filters and of selectors, and 0
//   names    sorted hashes of names that are blocked with all below them. The
//            lowest bit is 1 if that only counts on other sites
//   index    sorted pairs: hash of a name or of a word, and where its filter is
//   filters  flags, kinds of request, number of sites it is for and not for, how far
//            the word is from the start, the hashes of those sites, and the pattern
//
// Between index and filters are the things to hide: sorted pairs of a site's hash,
// where name.* stands for name with any ending, and where its selector is. The
// selectors come last. One with - in front is an exception, -* to all of them, and
// after a tab comes what to do instead of hiding.
//
// In a pattern * is any text, ^ is anything that ends a word, or the end, and | is
// the start of a name. All numbers are little-endian, as on the phone and on a PC.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum blocklist_kind { BLOCK_IMAGE = 1, BLOCK_STYLE = 2, BLOCK_FRAME = 4, BLOCK_OTHER = 8 };
enum { BLOCK_ALLOW = 1, BLOCK_IMPORTANT = 2, BLOCK_FIRST = 4, BLOCK_THIRD = 8, BLOCK_NAMED = 16, BLOCK_ANYWHERE = 255 };

struct blocklist {
    const uint64_t *names;
    const struct blocklist_key { uint32_t hash, at; } *index;
    const struct blocklist_key *looks;
    const unsigned char *filters;
    const char *selectors;
    uint32_t name_count, index_count, look_count;
};

static inline bool blocklist_open(struct blocklist *list, const void *data, size_t size)
{
    struct { char magic[8]; uint32_t names, index, looks, filters, selectors, unused; } head;
    if (size < sizeof head || (uintptr_t)data % 8) return false;
    memcpy(&head, data, sizeof head);
    if (memcmp(head.magic, "OFBLOCK2", 8) || !head.filters || !head.selectors || size != sizeof head +
        (uint64_t)head.names * sizeof *list->names + ((uint64_t)head.index + head.looks) * sizeof *list->index +
        head.filters + head.selectors || ((const char *)data)[size - 1]) return false;
    list->names = (const void *)((const char *)data + sizeof head);
    list->index = (const void *)(list->names + head.names);
    list->looks = list->index + head.index;
    list->filters = (const void *)(list->looks + head.looks);
    list->selectors = (const char *)list->filters + head.filters;
    list->name_count = head.names;
    list->index_count = head.index;
    list->look_count = head.looks;
    return true;
}

static inline uint64_t blocklist_hash(uint64_t hash, char c) { return (hash ^ (unsigned char)c) * 0x100000001b3; }
static inline uint32_t blocklist_short(uint64_t hash) { return (uint32_t)(hash ^ hash >> 32); }
#define BLOCKLIST_SEED 0xcbf29ce484222325

static inline bool blocklist_word(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }

static inline bool blocklist_glob(const char *p, const char *s)
{
    const char *star = NULL, *from = NULL;
    for (;;) {
        if (*p == '*') {
            star = ++p;
            from = s;
            if (!*p) return true;
        } else if (*p && (*p == '^' ? !*s || !(blocklist_word(*s) || strchr("_-.%", *s)) :
                          *p == '|' ? *s == '/' || *s == '.' : *p == *s)) {
            p++;
            if (*s) s++;
        } else if (!*p && !*s) return true;
        else if (!star || !*from) return false;
        else {
            p = star;
            s = ++from;
        }
    }
}

// The name from its end to its start, so each parent's hash comes along the way.
enum { BLOCKLIST_PARTS = 8 };
static inline int blocklist_parents(const char *host, size_t length, uint64_t hash[static BLOCKLIST_PARTS],
                                    size_t start[static BLOCKLIST_PARTS])
{
    uint64_t value = BLOCKLIST_SEED;
    int count = 0;
    for (size_t i = length; i-- && count < BLOCKLIST_PARTS;) {
        value = blocklist_hash(value, host[i]);
        if (i && host[i - 1] != '.') continue;
        hash[count] = value;
        start[count++] = i;
    }
    return count;
}

static inline bool blocklist_lists(const unsigned char *sites, int count, const uint64_t *page, int parts)
{
    for (int i = 0; i < count; i++) {
        uint32_t site;
        memcpy(&site, sites + i * 4, 4);
        for (int j = 0; j < parts; j++)
            if (site == blocklist_short(page[j])) return true;
    }
    return false;
}

struct blocklist_request {
    const char *url, *word;     // in the address
    const char *rest;           // what comes after the name that is looked up, or NULL
    const uint64_t *page;
    int parts;
    bool third;
    enum blocklist_kind kind;
};

static inline bool blocklist_fits(const char *pattern, int before, const struct blocklist_request *request)
{
    if (request->rest) return blocklist_glob(pattern, request->rest);
    if (before == BLOCK_ANYWHERE) return blocklist_glob(pattern, request->url);
    // Most are known to be wrong after one letter this way.
    return request->word - request->url >= before && blocklist_glob(pattern + 1, request->word - before);
}

static inline uint32_t blocklist_first(const struct blocklist_key *keys, uint32_t count, uint32_t hash)
{
    uint32_t low = 0, high = count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (keys[middle].hash < hash) low = middle + 1;
        else high = middle;
    }
    return low;
}

static inline int blocklist_filters(const struct blocklist *list, uint32_t hash, const struct blocklist_request *request)
{
    uint32_t low = blocklist_first(list->index, list->index_count, hash);
    int found = 0;
    for (; low < list->index_count && list->index[low].hash == hash; low++) {
        const unsigned char *filter = list->filters + list->index[low].at;
        int flags = filter[0];
        uint16_t sites, others;
        memcpy(&sites, filter + 2, 2);
        memcpy(&others, filter + 4, 2);
        if (!(flags & BLOCK_NAMED) != !request->rest || !(filter[1] & request->kind) ||
            (flags & BLOCK_FIRST && request->third) || (flags & BLOCK_THIRD && !request->third)) continue;
        const unsigned char *for_sites = filter + 8, *not_sites = for_sites + sites * 4;
        if ((sites && !blocklist_lists(for_sites, sites, request->page, request->parts)) ||
            blocklist_lists(not_sites, others, request->page, request->parts) ||
            !blocklist_fits((const char *)not_sites + others * 4, filter[6], request)) continue;
        found |= flags & BLOCK_ALLOW ? BLOCK_ALLOW : flags & BLOCK_IMPORTANT ? BLOCK_IMPORTANT : BLOCK_NAMED;
    }
    return found;
}

// The address in small letters, the name of the site whose page asks, whether the
// two belong to different owners, and what is asked for.
static inline bool blocklist_blocks(const struct blocklist *list, const char *url, const char *site, bool third,
                                    enum blocklist_kind kind)
{
    const char *host = strstr(url, "://");
    if (!host || strncmp(url, "http", 4)) return false;
    host += 3;
    size_t length = strcspn(host, "/:?#"), start[BLOCKLIST_PARTS];
    uint64_t hash[BLOCKLIST_PARTS], page[BLOCKLIST_PARTS];
    struct blocklist_request request = { .url = url, .rest = host + length, .page = page, .third = third, .kind = kind };
    request.parts = blocklist_parents(site, strlen(site), page, start);
    int found = 0, parts = blocklist_parents(host, length, hash, start);
    for (int i = 1; i < parts; i++) {       // the first is the com or uk
        uint32_t low = 0, high = list->name_count;
        uint64_t name = hash[i] & ~(uint64_t)1;
        while (low < high) {
            uint32_t middle = low + (high - low) / 2;
            if (list->names[middle] < name) low = middle + 1;
            else high = middle;
        }
        if (low < list->name_count && (list->names[low] & ~(uint64_t)1) == name &&
            (third || !(list->names[low] & 1))) found |= BLOCK_NAMED;
        found |= blocklist_filters(list, blocklist_short(hash[i]), &request);
    }
    request.rest = NULL;
    for (const char *p = host; *p;) {
        if (!blocklist_word(*p)) {
            p++;
            continue;
        }
        request.word = p;
        while (blocklist_word(*p)) p++;
        if (p - request.word < 2) continue;
        uint64_t value = BLOCKLIST_SEED;
        for (const char *c = p; c-- > request.word;) value = blocklist_hash(value, *c);
        found |= blocklist_filters(list, blocklist_short(value), &request);
    }
    return found & BLOCK_IMPORTANT || (found & BLOCK_NAMED && !(found & BLOCK_ALLOW));
}

// Calls back for every selector that is for this site or one above it. Ending is
// how many letters of the name belong to its .com or .co.uk, with the dot.
static inline void blocklist_hides(const struct blocklist *list, const char *site, size_t ending,
                                   void (*found)(const char *selector, void *data), void *data)
{
    size_t length = strlen(site), start[BLOCKLIST_PARTS];
    uint64_t hash[BLOCKLIST_PARTS];
    for (int any = 0; any < 2; any++) {
        char name[256];
        if (length >= sizeof name || ending >= length) return;
        memcpy(name, site, length + 1);
        if (any) strcpy(name + length - ending, ".*");
        int parts = blocklist_parents(name, strlen(name), hash, start);
        for (int i = 1; i < parts; i++) {
            uint32_t key = blocklist_short(hash[i]);
            for (uint32_t at = blocklist_first(list->looks, list->look_count, key);
                 at < list->look_count && list->looks[at].hash == key; at++)
                found(list->selectors + list->looks[at].at, data);
        }
    }
}
