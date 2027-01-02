#define _GNU_SOURCE
#include "web.h"
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MOST = 32 << 20 };
struct taking { web_sink *sink; void *ctx; size_t got; struct web *web; };

static void note_where(struct web *w)
{
    const char *where = NULL;
    curl_easy_getinfo(w->curl, CURLINFO_RESPONSE_CODE, &w->status);
    curl_easy_getinfo(w->curl, CURLINFO_EFFECTIVE_URL, &where);
    if (where && strlen(where) < sizeof w->where) strcpy(w->where, where);
}

static int stopped(void *ctx, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d)
{
    (void)ctx, (void)a, (void)b, (void)c, (void)d;
    struct pollfd p = { .fd = wire_stop, .events = POLLIN };
    return wire_stop >= 0 && poll(&p, 1, 0) > 0;
}
static size_t take(char *bytes, size_t one, size_t size, void *ctx)
{
    (void)one;
    struct taking *t = ctx;
    if (!t->got) note_where(t->web); // Whoever reads it may want to know.
    t->got += size;
    if (t->got > MOST) return 0;
    bool good = !t->sink || t->web->status < 200 || t->web->status >= 300 || t->sink(t->ctx, bytes, size);
    if (wire_waits) wire_waits(wire_waits_ctx);
    return good ? size : 0;
}
static size_t header(char *bytes, size_t one, size_t size, void *ctx)
{
    (void)one;
    struct web *w = ctx;
    if (size > 5 && !strncasecmp(bytes, "etag:", 5)) {
        size_t from = 5, to = size;
        while (from < to && bytes[from] == ' ') ++from;
        while (to > from && strchr(" \r\n", bytes[to-1])) --to;
        if (to - from < sizeof w->etag) snprintf(w->etag, sizeof w->etag, "%.*s", (int)(to - from), bytes + from);
    }
    return size;
}

bool web_do(struct web *w, const char *method, const char *url, const char *user, const char *secret,
            const char *const *headers, const char *body, size_t size, web_sink *sink, void *ctx)
{
    if (!w->curl && !(w->curl = curl_easy_init())) return false;
    CURL *c = w->curl;
    curl_easy_reset(c); // Keeps the line.
    struct taking taking = { .sink = sink, .ctx = ctx, .web = w };
    struct curl_slist *list = NULL;
    for (; headers && *headers; ++headers) list = curl_slist_append(list, *headers);
    w->status = 0;
    *w->etag = *w->where = 0;
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L); // It doesn't pass the password on to another server.
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(c, CURLOPT_SSLVERSION, (long)CURL_SSLVERSION_TLSv1_2);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 30L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 60L);
    curl_easy_setopt(c, CURLOPT_PROXY, "");
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(c, CURLOPT_USERAGENT, "OpenFlip Mail");
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, stopped);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, take);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &taking);
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, header);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, w);
    if (user && secret) {
        curl_easy_setopt(c, CURLOPT_HTTPAUTH, (long)CURLAUTH_BASIC);
        curl_easy_setopt(c, CURLOPT_USERNAME, user);
        curl_easy_setopt(c, CURLOPT_PASSWORD, secret);
    } else if (secret) {
        curl_easy_setopt(c, CURLOPT_HTTPAUTH, (long)CURLAUTH_BEARER);
        curl_easy_setopt(c, CURLOPT_XOAUTH2_BEARER, secret);
    }
    if (body) {
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, body);
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)size);
    }
    curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, method);
    list = curl_slist_append(list, "Expect:");
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, list);
#ifdef MAIL_TEST
    if (getenv("OPENFLIP_MAIL_CA")) curl_easy_setopt(c, CURLOPT_CAINFO, getenv("OPENFLIP_MAIL_CA"));
#endif
    CURLcode did = curl_easy_perform(c);
    curl_slist_free_all(list);
    note_where(w);
    w->why = did == CURLE_OK ? WIRE_FINE : did == CURLE_PEER_FAILED_VERIFICATION || did == CURLE_SSL_CONNECT_ERROR ? WIRE_UNSAFE : WIRE_OFFLINE;
    // An answer that broke off isn't one. What came of it is checked by who reads it.
    if (did != CURLE_OK && did != CURLE_WRITE_ERROR) w->status = 0;
    return w->status > 0;
}

void web_close(struct web *w)
{
    if (w->curl) curl_easy_cleanup(w->curl);
    w->curl = NULL;
}

bool web_join(char *out, size_t size, const char *base, const char *link)
{
    CURLU *u = curl_url();
    char *whole = NULL;
    bool good = u && !curl_url_set(u, CURLUPART_URL, base, 0) && !curl_url_set(u, CURLUPART_URL, link, CURLU_URLENCODE | CURLU_ALLOW_SPACE) &&
                !curl_url_get(u, CURLUPART_URL, &whole, 0) && strlen(whole) < size;
    if (good) strcpy(out, whole);
    curl_free(whole);
    curl_url_cleanup(u);
    return good;
}
