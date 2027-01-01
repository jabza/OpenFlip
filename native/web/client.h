#pragma once
// The shell owns input and the framebuffer. A Web Tool may only send
// complete RGB565 frames on its own short-lived Unix socket.
#include "frame.h"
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

static inline bool web_input_key(enum handset_key key)
{
    return (key >= HS_UP && key <= HS_BACK) ||
           (key >= HS_DIGIT_0 && key <= HS_HASH) ||
           (key >= HS_HOLD_0 && key <= HS_HOLD_9);
}

static inline bool web_send_key(int fd, enum handset_key key)
{
    uint8_t code = (uint8_t)key;
    return (web_input_key(key) || key == HS_RIGHT_SOFT || key == HS_LEFT_SOFT) &&
           send(fd, &code, 1, MSG_DONTWAIT | MSG_NOSIGNAL) == 1;
}

static inline bool web_visibility(int fd, bool visible)
{
    uint8_t code = visible ? WEB_SHOW : WEB_HIDE;
    return send(fd, &code, 1, MSG_DONTWAIT | MSG_NOSIGNAL) == 1;
}

enum web_read_result { WEB_WAIT, WEB_FRAME, WEB_EOF, WEB_ERROR };
static inline enum web_read_result web_receive(int fd, uint16_t pixels[static WEB_PIXELS])
{
    struct iovec io = { .iov_base = pixels, .iov_len = WEB_FRAME_BYTES };
    struct msghdr packet = { .msg_iov = &io, .msg_iovlen = 1 };
    ssize_t n = recvmsg(fd, &packet, MSG_DONTWAIT | MSG_TRUNC);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
        return WEB_WAIT;
    if (n < 0) return WEB_ERROR;
    if (packet.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) { errno = EPROTO; return WEB_ERROR; }
    if (!n) return WEB_EOF;
    // Never present or cache an incomplete packet. The next full LVGL
    // refresh replaces the buffer before returning it to the screen.
    if (n != WEB_FRAME_BYTES) { errno = EPROTO; return WEB_ERROR; }
    return WEB_FRAME;
}
