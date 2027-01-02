#pragma once
// The shell's end of the socket in link.h. The shell owns input and the panel,
// and a host can only offer pictures and text for the page area.
#include "frame.h"
#include "link.h"
#include "../handset.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define WEB_SOCKET_PATH "/run/openflip-web.sock"
#define WEB_FRAME_BYTES (WEB_PIXELS * sizeof(uint16_t))

// The first packet. Zone and language may be NULL.
static inline void web_hello(char out[static WEB_HELLO_MAX], const char *id, const char *zone, const char *language, bool layouts)
{
    snprintf(out, WEB_HELLO_MAX, "%s%s%s%s%s%s", id, zone ? "\nz" : "", zone ? zone : "", language ? "\nl" : "", language ? language : "",
             layouts ? "" : "\np");
}

static inline int web_connect(const char *path, const char *hello)
{
    struct sockaddr_un peer = { .sun_family = AF_UNIX };
    if (!path || !hello || !*hello || strlen(path) >= sizeof(peer.sun_path) || strlen(hello) >= WEB_HELLO_MAX)
        return -1;
    memcpy(peer.sun_path, path, strlen(path) + 1);
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    // AF_UNIX reports a full listen queue immediately. Never queue an intent
    // for replay after a lid close or while a phone call is in progress.
    if (connect(fd, (struct sockaddr *)&peer, sizeof(peer)) ||
        send(fd, hello, strlen(hello), MSG_NOSIGNAL | MSG_DONTWAIT) != (ssize_t)strlen(hello)) {
        close(fd);
        return -1;
    }
    return fd;
}

static inline bool web_send_key(int fd, enum handset_key key)
{
    uint8_t code = (uint8_t)key;
    return send(fd, &code, 1, MSG_DONTWAIT | MSG_NOSIGNAL) == 1;
}

static inline bool web_visibility(int fd, bool visible)
{
    uint8_t code = visible ? WEB_SHOW : WEB_HIDE;
    return send(fd, &code, 1, MSG_DONTWAIT | MSG_NOSIGNAL) == 1;
}

enum web_read_result { WEB_WAIT, WEB_PICTURE, WEB_TEXT, WEB_EOF, WEB_ERROR };
// One packet. Part of a picture goes straight to its place in the buffer, and the
// last one says that the page is there. Anything else must be a short text.
// Only text y may bring an open file, which is the caller's then. Else it's -1.
static inline enum web_read_result web_receive(int fd, uint16_t pixels[static WEB_PIXELS], int *rows,
                                               char text[static WEB_TEXT_MAX], size_t *size, int *file)
{
    struct web_part part = { .zero = 1 };
    ssize_t n = recv(fd, &part, sizeof part, MSG_PEEK | MSG_TRUNC | MSG_DONTWAIT);
    if (n < 0) return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? WEB_WAIT : WEB_ERROR;
    if (!n) return WEB_EOF;
    enum { ROW = WEB_WIDTH * sizeof *pixels };
    bool picture = n > (ssize_t)sizeof part && !part.zero;
    size_t bytes = (size_t)n - (picture ? sizeof part : 0);
    int end = picture ? part.top + (int)(bytes / ROW) : 0;
    bool page = end == WEB_HEIGHT || end == WEB_PAGE_H || end == WEB_SHORT_H;
    if (picture ? bytes % ROW || end > WEB_HEIGHT || (part.last && !page) : n > WEB_TEXT_MAX) { errno = EPROTO; return WEB_ERROR; }
    struct iovec to[] = { { &part, sizeof part }, { picture ? (void *)(pixels + part.top * WEB_WIDTH) : text, bytes } };
    union { struct cmsghdr head; char room[CMSG_SPACE(sizeof(int))]; } extra;
    struct msghdr packet = { .msg_iov = picture ? to : to + 1, .msg_iovlen = picture ? 2 : 1, .msg_control = &extra, .msg_controllen = sizeof extra };
    *file = -1;
    ssize_t got = recvmsg(fd, &packet, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
    struct cmsghdr *beside = got < 0 ? NULL : CMSG_FIRSTHDR(&packet);
    if (beside && beside->cmsg_level == SOL_SOCKET && beside->cmsg_type == SCM_RIGHTS && beside->cmsg_len == CMSG_LEN(sizeof(int)))
        memcpy(file, CMSG_DATA(beside), sizeof(int));
    bool given = !picture && got == 1 && *text == 'y';
    if (got != n || packet.msg_flags & (MSG_TRUNC | MSG_CTRUNC) || given != (*file >= 0)) {
        if (*file >= 0) close(*file);
        *file = -1;
        errno = EPROTO;
        return WEB_ERROR;
    }
    if (picture && !part.last) return WEB_WAIT;
    if (picture) *rows = end;
    else *size = (size_t)n;
    return picture ? WEB_PICTURE : WEB_TEXT;
}
