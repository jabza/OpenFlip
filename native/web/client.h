#pragma once
// The shell's end of the socket in link.h. The shell owns input and the panel,
// and a host can only offer pictures and text for the page area.
#include "frame.h"
#include "link.h"
#include "../handset.h"
#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define WEB_SOCKET_PATH "/run/openflip-web.sock"
#define WEB_FRAME_BYTES (WEB_PIXELS * sizeof(uint16_t))

static inline int web_connect(const char *path, const char *id)
{
    struct sockaddr_un peer = { .sun_family = AF_UNIX };
    if (!path || !id || !*id || strlen(path) >= sizeof(peer.sun_path) || strlen(id) > 32)
        return -1;
    memcpy(peer.sun_path, path, strlen(path) + 1);
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    // AF_UNIX reports a full listen queue immediately. Never queue an intent
    // for replay after a lid close or while a phone call is in progress.
    if (connect(fd, (struct sockaddr *)&peer, sizeof(peer)) ||
        send(fd, id, strlen(id), MSG_NOSIGNAL | MSG_DONTWAIT) != (ssize_t)strlen(id)) {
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
// One packet. A picture is a whole page of either height and goes straight to
// its buffer. Anything else must be a short text.
static inline enum web_read_result web_receive(int fd, uint16_t pixels[static WEB_PIXELS], int *rows,
                                               char text[static WEB_TEXT_MAX], size_t *size)
{
    ssize_t n = recv(fd, NULL, 0, MSG_PEEK | MSG_TRUNC | MSG_DONTWAIT);
    if (n < 0) return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? WEB_WAIT : WEB_ERROR;
    if (!n) return WEB_EOF;
    bool picture = n == WEB_FRAME_BYTES || n == WEB_PAGE_H * WEB_WIDTH * (ssize_t)sizeof *pixels ||
                   n == WEB_SHORT_H * WEB_WIDTH * (ssize_t)sizeof *pixels;
    if (!picture && n > WEB_TEXT_MAX) { errno = EPROTO; return WEB_ERROR; }
    struct iovec io = { .iov_base = picture ? (void *)pixels : text, .iov_len = (size_t)n };
    struct msghdr packet = { .msg_iov = &io, .msg_iovlen = 1 };
    ssize_t got = recvmsg(fd, &packet, MSG_DONTWAIT);
    if (got != n || packet.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) { errno = EPROTO; return WEB_ERROR; }
    if (picture) *rows = (int)(n / (WEB_WIDTH * (ssize_t)sizeof *pixels));
    else *size = (size_t)n;
    return picture ? WEB_PICTURE : WEB_TEXT;
}
