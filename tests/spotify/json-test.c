// cc -fsanitize=address,undefined -Inative/spotify tests/spotify/json-test.c native/spotify/json.c
#include "json.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)

int main(void)
{
    static const char doc[] = " {\"a\": {\"b\": [1, {\"c\": \"x\\\"y\"}, [ ], null]}, \"n\": -12.7e1, \"t\":true,\n"
        " \"s\": \"caf\\u00e9 \\ud83c\\udfb5 \\ud83c caf\xc3\xa9\\n!\", \"url\": \"https:\\/\\/x\", \"e\": {}, \"last\": 5 } ";
    char out[64];
    CHECK(json_good(doc));
    CHECK(json_text(json_at(doc, "a/b/1/c"), out, sizeof out) && !strcmp(out, "x\"y"));
    CHECK(json_number(json_at(doc, "a/b/0"), 0) == 1 && json_number(json_at(doc, "n"), 0) == -127 && json_number(json_at(doc, "last"), 0) == 5);
    CHECK(json_is(json_at(doc, "t"), "true") && json_is(json_at(doc, "a/b/3"), "null") && !json_is(json_at(doc, "t"), "tru"));
    CHECK(json_text(json_at(doc, "s"), out, sizeof out) && !strcmp(out, "caf\xc3\xa9 \xf0\x9f\x8e\xb5 \xef\xbf\xbd caf\xc3\xa9 !"));
    CHECK(json_text(json_at(doc, "s"), out, 5) && !strcmp(out, "caf"));
    CHECK(json_text(json_at(doc, "url"), out, sizeof out) && json_is(json_at("{\"x\":\"track\"}", "x"), "track"));
    CHECK(!json_at(doc, "a/b/4") && !json_at(doc, "x") && !json_at(doc, "a/x/y") && !json_at(doc, "t/x") && !json_at(doc, "e/x"));
    CHECK(!json_text(json_at(doc, "last"), out, sizeof out) && !*out && json_number(json_at(doc, "s"), 7) == 7 && json_number(NULL, 3) == 3);
    int n = 0;
    for (const char *e = json_first(json_at(doc, "a/b")); e; e = json_next(e)) ++n;
    CHECK(n == 4 && !json_first(json_at(doc, "a/b/2")) && !json_first(json_at(doc, "e")));
    static const char *const bad[] = { "", "{", "[1,", "[1 2]", "{\"a\" 1}", "{\"a\":1,}", "\"abc", "\"\\x\"", "\"\\u12g4\"", "{1:2}", "[1]]", "[}", "{\"a\":[1}", "\"a\nb\"" };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) CHECK(!json_good(bad[i]));
    char deep[200];
    memset(deep, '[', sizeof deep - 1);
    deep[sizeof deep - 1] = 0;
    CHECK(!json_good(deep));
    CHECK(json_quote(out, sizeof out, "a\"b\\c\n") && !strcmp(out, "\"a\\\"b\\\\c \"") && !json_quote(out, 6, "abcdef"));
    // Every way to break it off, and a byte that changed, end without a crash
    for (size_t cut = 0; cut < sizeof doc - 1; ++cut) {
        char *part = strndup(doc, cut);
        for (int change = 0; change < 2 && cut; ++change) {
            if (change) part[rand() % (int)cut] = "{}[]\",:\\u"[rand() % 9];
            json_good(part);
            json_text(json_at(part, "s"), out, sizeof out);
            json_at(part, "a/b/2/0");
            for (const char *e = json_first(json_at(part, "a/b")); e; e = json_next(e)) json_number(e, 0);
        }
        free(part);
    }
    puts("OPENFLIP_SPOTIFY_JSON_OK");
    return 0;
}
