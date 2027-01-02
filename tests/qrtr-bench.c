/* A computer's kernel has no QRTR, the sockets to the phone's modem. With
 * -Wl,--wrap=socket,--wrap=sendto,--wrap=recvfrom,--wrap=getsockname each
 * becomes a Unix socket to $QRTR, where a test plays the modem. The address
 * comes first in each message. */
#define _GNU_SOURCE
#include <errno.h>
#include <linux/qrtr.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/un.h>

int __real_socket(int, int, int);
ssize_t __real_sendto(int, const void *, size_t, int, const struct sockaddr *, socklen_t);
ssize_t __real_recvfrom(int, void *, size_t, int, struct sockaddr *, socklen_t *);
int __real_getsockname(int, struct sockaddr *, socklen_t *);
static int modem = -1;

int __wrap_socket(int family, int type, int protocol)
{
    struct sockaddr_un at = {.sun_family = AF_UNIX};
    if (family != 42) return __real_socket(family, type, protocol);
    if (!getenv("QRTR")) return errno = EAFNOSUPPORT, -1;
    modem = __real_socket(AF_UNIX, type, 0);
    bind(modem, (struct sockaddr *)&at, sizeof at.sun_family);
    strncpy(at.sun_path, getenv("QRTR"), sizeof at.sun_path - 1);
    connect(modem, (struct sockaddr *)&at, sizeof at);
    return modem;
}

ssize_t __wrap_sendto(int fd, const void *data, size_t size, int flags, const struct sockaddr *to, socklen_t length)
{
    if (!to || to->sa_family != 42) return __real_sendto(fd, data, size, flags, to, length);
    if (flags & ~MSG_DONTWAIT) return errno = EINVAL, -1;       /* as the kernel does */
    struct iovec parts[] = {{(void *)to, sizeof(struct sockaddr_qrtr)}, {(void *)data, size}};
    ssize_t n = sendmsg(fd, &(struct msghdr){.msg_iov = parts, .msg_iovlen = 2}, flags);
    return n < 0 ? n : n - (ssize_t)sizeof(struct sockaddr_qrtr);
}

ssize_t __wrap_recvfrom(int fd, void *data, size_t size, int flags, struct sockaddr *from, socklen_t *length)
{
    if (fd != modem || *length != sizeof(struct sockaddr_qrtr)) return __real_recvfrom(fd, data, size, flags, from, length);
    struct iovec parts[] = {{from, sizeof(struct sockaddr_qrtr)}, {data, size}};
    ssize_t n = recvmsg(fd, &(struct msghdr){.msg_iov = parts, .msg_iovlen = 2}, flags);
    return n < 0 ? n : n - (ssize_t)sizeof(struct sockaddr_qrtr);
}

int __wrap_getsockname(int fd, struct sockaddr *at, socklen_t *length)
{
    if (fd != modem || *length != sizeof(struct sockaddr_qrtr)) return __real_getsockname(fd, at, length);
    *(struct sockaddr_qrtr *)at = (struct sockaddr_qrtr){.sq_family = 42, .sq_node = 1, .sq_port = 4000};
    return 0;
}
