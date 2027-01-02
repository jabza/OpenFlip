// Answers one question per line: site, kind, other site or not, address. Kind 0
// asks what to hide on the site, with the length of its .com in the next place.
#include "../../native/web/blocklist.h"
#include <stdio.h>
#include <stdlib.h>

static void hide(const char *selector, void *data)
{
    (void)data;
    printf("%s\x1f", selector);
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    FILE *file = fopen(argv[1], "rb");
    if (!file || fseek(file, 0, SEEK_END)) return 2;
    size_t size = (size_t)ftell(file);
    rewind(file);
    // Exactly as long as the table, so that reading past it is found.
    unsigned char *data = malloc(size);
    struct blocklist list;
    if (!data || fread(data, 1, size, file) != size || !blocklist_open(&list, data, size)) return 3;
    char site[256], url[4096];
    int kind, third;
    while (scanf("%255s %d %d %4095s", site, &kind, &third, url) == 4) {
        if (kind) printf("%d", blocklist_blocks(&list, url, site, third, (enum blocklist_kind)kind));
        else blocklist_hides(&list, site, (size_t)third, hide, NULL);
        puts("");
    }
    for (size_t cut = 0; cut < size; cut += size / 50 + 1)
        if (blocklist_open(&list, data, cut)) return 4;
    data[0] ^= 1;
    if (blocklist_open(&list, data, size)) return 5;
    free(data);
    fclose(file);
}
