#define _GNU_SOURCE
#include "wire.h"
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { CONNECT_S = 30, QUIET_MS = 60000 };
int wire_stop = -1;
void (*wire_waits)(void *ctx);
void *wire_waits_ctx;

static int stopped(void *ctx, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d)
{
    (void)ctx, (void)a, (void)b, (void)c, (void)d;
    struct pollfd p = { .fd = wire_stop, .events = POLLIN };
    return wire_stop >= 0 && poll(&p, 1, 0) > 0;
}

bool wire_open(struct wire *w, const char *server, int port)
{
    memset(w, 0, sizeof *w);
    w->why = WIRE_OFFLINE;
    char url[160];
    snprintf(url, sizeof url, strchr(server, ':') ? "https://%s/" : "https://%s:%d/", server, port);
    if (!(w->curl = curl_easy_init())) return false;
    curl_easy_setopt(w->curl, CURLOPT_URL, url);
    curl_easy_setopt(w->curl, CURLOPT_CONNECT_ONLY, 1L);
    curl_easy_setopt(w->curl, CURLOPT_SSL_ENABLE_ALPN, 0L); // It isn't a web server.
    curl_easy_setopt(w->curl, CURLOPT_SSLVERSION, (long)CURL_SSLVERSION_TLSv1_2);
    curl_easy_setopt(w->curl, CURLOPT_CONNECTTIMEOUT, (long)CONNECT_S);
    curl_easy_setopt(w->curl, CURLOPT_PROXY, "");
    curl_easy_setopt(w->curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(w->curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(w->curl, CURLOPT_XFERINFOFUNCTION, stopped);
#ifdef MAIL_TEST
    if (getenv("OPENFLIP_MAIL_CA")) curl_easy_setopt(w->curl, CURLOPT_CAINFO, getenv("OPENFLIP_MAIL_CA"));
#endif
    CURLcode did = curl_easy_perform(w->curl);
    if (did == CURLE_OK) return w->why = WIRE_FINE, true;
    if (did == CURLE_PEER_FAILED_VERIFICATION || did == CURLE_SSL_CONNECT_ERROR) w->why = WIRE_UNSAFE;
    enum wire_end why = w->why;
    wire_close(w);
    w->why = why;
    return false;
}

void wire_close(struct wire *w)
{
    if (w->curl) curl_easy_cleanup(w->curl);
    w->curl = NULL;
    w->start = w->end = 0;
}

static bool lost(struct wire *w)
{
    wire_close(w);
    w->why = WIRE_LOST;
    return false;
}

static bool ready(struct wire *w, short events)
{
    curl_socket_t socket = CURL_SOCKET_BAD;
    curl_easy_getinfo(w->curl, CURLINFO_ACTIVESOCKET, &socket);
    if (socket == CURL_SOCKET_BAD) return false;
    struct pollfd p[2] = { { .fd = socket, .events = events }, { .fd = wire_stop, .events = POLLIN } };
    if (wire_waits) wire_waits(wire_waits_ctx);
    int n = poll(p, 2, QUIET_MS);
    return n > 0 && !p[1].revents;
}

bool wire_send(struct wire *w, const char *bytes, size_t size)
{
    while (w->curl && size) {
        size_t sent = 0;
        CURLcode did = curl_easy_send(w->curl, bytes, size, &sent);
        if (did == CURLE_AGAIN ? !ready(w, POLLOUT) : did != CURLE_OK) return lost(w);
        bytes += sent;
        size -= sent;
    }
    return w->curl != NULL;
}

bool wire_say(struct wire *w, const char *format, ...)
{
    char *line = NULL;
    va_list args;
    va_start(args, format);
    int n = vasprintf(&line, format, args);
    va_end(args);
    bool sent = n >= 0 && wire_send(w, line, (size_t)n) && wire_send(w, "\r\n", 2);
    if (n >= 0) {
        explicit_bzero(line, (size_t)n); // It may have been a password.
        free(line);
    }
    return sent;
}

int wire_byte(struct wire *w)
{
    while (w->curl && w->start == w->end) {
        size_t got = 0;
        CURLcode did = curl_easy_recv(w->curl, w->data, sizeof w->data, &got);
        if (did == CURLE_AGAIN ? !ready(w, POLLIN) : did != CURLE_OK || !got) return lost(w), -1;
        w->start = 0;
        w->end = did == CURLE_OK ? got : 0;
    }
    return w->curl ? (unsigned char)w->data[w->start++] : -1;
}

bool wire_read(struct wire *w, char *out, size_t size)
{
    while (size) {
        int first = wire_byte(w);
        if (first < 0) return false;
        *out++ = (char)first;
        --size;
        size_t n = w->end - w->start < size ? w->end - w->start : size;
        memcpy(out, w->data + w->start, n);
        w->start += n;
        out += n;
        size -= n;
    }
    return true;
}
