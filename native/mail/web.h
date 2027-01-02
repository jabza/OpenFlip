// One request to a web server after the other, over the same line if it can be.
#pragma once
#include "wire.h"

struct web {
    CURL *curl;
    long status;             // Of the last answer, or 0
    enum wire_end why;
    char etag[128], where[512]; // Where the answer came from in the end
};
typedef bool web_sink(void *ctx, const char *bytes, size_t size); // False stops it.
// A secret without a user is a token. Headers is a list that ends with NULL.
// False if no answer came.
bool web_do(struct web *w, const char *method, const char *url, const char *user, const char *secret,
            const char *const *headers, const char *body, size_t size, web_sink *sink, void *ctx);
void web_close(struct web *w);
bool web_join(char *out, size_t size, const char *base, const char *link); // A link as the page at base means it
