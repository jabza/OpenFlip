// Several requests at a time with libcurl, driven by the service's own loop.
#define _GNU_SOURCE
#include "service.h"
#include <curl/curl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <unistd.h>

struct request {
    CURL *curl;
    struct curl_slist *headers;
    net_done done;
    void *ctx;
    void (*progress)(int);
    int file, percent;
    char *body;
    size_t size, room, most;
};
static CURLM *multi;
static sd_event_source *alarm_clock;

static size_t take(const char *data, size_t one, size_t n, void *ctx)
{
    struct request *r = ctx;
    (void)one;
    if (n > r->most - r->size) return 0;
    if (r->file) {
        for (size_t at = 0; at < n;) {
            ssize_t wrote = write(r->file, data + at, n - at);
            if (wrote <= 0) return 0;
            at += (size_t)wrote;
        }
    } else {
        if (r->size + n + 1 > r->room) {
            size_t room = (r->size + n + 1) * 2;
            char *more = realloc(r->body, room);
            if (!more) return 0;
            r->body = more, r->room = room;
        }
        memcpy(r->body + r->size, data, n);
        r->body[r->size + n] = 0;
    }
    r->size += n;
    return n;
}
static int progress(void *ctx, curl_off_t all, curl_off_t now, curl_off_t up, curl_off_t sent)
{
    struct request *r = ctx;
    (void)up, (void)sent;
    int percent = all > 0 ? (int)(now * 100 / all) : 0;
    if (percent != r->percent) r->progress(r->percent = percent);
    return 0;
}

static void finished(void)
{
    CURLMsg *message;
    int left;
    while ((message = curl_multi_info_read(multi, &left))) {
        if (message->msg != CURLMSG_DONE) continue;
        struct request *r;
        long status = 0;
        curl_off_t wait = 0;
        curl_easy_getinfo(message->easy_handle, CURLINFO_PRIVATE, &r);
        if (!message->data.result) curl_easy_getinfo(r->curl, CURLINFO_RESPONSE_CODE, &status);
        curl_easy_getinfo(r->curl, CURLINFO_RETRY_AFTER, &wait);
        curl_multi_remove_handle(multi, r->curl);
        curl_easy_cleanup(r->curl);
        curl_slist_free_all(r->headers);
        r->done((int)status, r->body ? r->body : "", wait > 86400 ? 86400 : (int)wait, r->ctx);
        // A token may have been in it.
        if (r->body) explicit_bzero(r->body, r->size);
        free(r->body);
        free(r);
    }
}
static int ready(sd_event_source *source, int fd, uint32_t events, void *ctx)
{
    (void)source, (void)ctx;
    int running, what = (events & EPOLLIN ? CURL_CSELECT_IN : 0) | (events & EPOLLOUT ? CURL_CSELECT_OUT : 0) |
                        (events & (EPOLLERR | EPOLLHUP) ? CURL_CSELECT_ERR : 0);
    curl_multi_socket_action(multi, fd, what, &running);
    finished();
    return 0;
}
static int late(sd_event_source *source, uint64_t at, void *ctx)
{
    (void)source, (void)at, (void)ctx;
    int running;
    curl_multi_socket_action(multi, CURL_SOCKET_TIMEOUT, 0, &running);
    finished();
    return 0;
}
static int watch(CURL *curl, curl_socket_t fd, int what, void *ctx, void *known)
{
    (void)curl, (void)ctx;
    sd_event_source *source = known;
    if (what == CURL_POLL_REMOVE) {
        sd_event_source_disable_unref(source);
        return 0;
    }
    uint32_t events = (what & CURL_POLL_IN ? EPOLLIN : 0) | (what & CURL_POLL_OUT ? EPOLLOUT : 0);
    if (source) sd_event_source_set_io_events(source, events);
    else if (sd_event_add_io(loop, &source, fd, events, ready, NULL) >= 0) curl_multi_assign(multi, fd, source);
    return 0;
}
static int when(CURLM *of, long ms, void *ctx)
{
    (void)of, (void)ctx;
    timer(&alarm_clock, ms, late);
    return 0;
}

bool net_start(void)
{
    if (curl_global_init(CURL_GLOBAL_DEFAULT) || !(multi = curl_multi_init())) return false;
    curl_multi_setopt(multi, CURLMOPT_SOCKETFUNCTION, watch);
    curl_multi_setopt(multi, CURLMOPT_TIMERFUNCTION, when);
    curl_multi_setopt(multi, CURLMOPT_MAX_HOST_CONNECTIONS, 2L);
    return true;
}
void net_stop(void)
{
    timer(&alarm_clock, -1, NULL);
    curl_multi_cleanup(multi);
}

void net_send(const struct net_ask *ask, net_done done, void *ctx)
{
    struct request *r = calloc(1, sizeof *r);
    if (!r || !(r->curl = curl_easy_init())) abort(); // systemd starts it again
    *r = (struct request){ .curl = r->curl, .done = done, .ctx = ctx, .progress = ask->progress, .file = ask->file, .most = ask->most, .percent = -1 };
    CURL *c = r->curl;
    curl_easy_setopt(c, CURLOPT_PRIVATE, r);
    curl_easy_setopt(c, CURLOPT_URL, ask->url);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, strncmp(SPOTIFY_API, "https:", 6) ? "http" : "https");
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 20L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, ask->file ? 1800L : 40L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, take);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, r);
    if (!ask->file) curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    if (ask->method) curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, ask->method);
    if (ask->body || (ask->method && strcmp(ask->method, "DELETE"))) curl_easy_setopt(c, CURLOPT_COPYPOSTFIELDS, ask->body ? ask->body : "");
    if (ask->type) r->headers = curl_slist_append(r->headers, ask->type);
    if (ask->bearer) {
        curl_easy_setopt(c, CURLOPT_HTTPAUTH, CURLAUTH_BEARER);
        curl_easy_setopt(c, CURLOPT_XOAUTH2_BEARER, ask->bearer);
    }
    if (r->headers) curl_easy_setopt(c, CURLOPT_HTTPHEADER, r->headers);
    if (ask->progress) {
        curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, progress);
        curl_easy_setopt(c, CURLOPT_XFERINFODATA, r);
    }
    curl_multi_add_handle(multi, c);
}
