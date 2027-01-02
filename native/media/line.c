#define _GNU_SOURCE
#include "line.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

bool media_line_ask(struct media_line *l, struct media_ask *ask, int beside)
{
    union { struct cmsghdr head; char room[CMSG_SPACE(sizeof(int))]; } extra = {0};
    struct iovec from = { ask, sizeof *ask };
    struct msghdr packet = { .msg_iov = &from, .msg_iovlen = 1 };
    if (beside >= 0) {
        packet.msg_control = &extra;
        packet.msg_controllen = sizeof extra;
        struct cmsghdr *c = CMSG_FIRSTHDR(&packet);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c), &beside, sizeof(int));
    }
    ask->number = ++l->number;
    return sendmsg(l->fd, &packet, MSG_NOSIGNAL | MSG_DONTWAIT) == (ssize_t)sizeof *ask;
}

// The other side can't make this smaller, which would end the shell at the next look.
static bool share(struct media_line *l)
{
    if (l->shared) return true;
    l->memory = memfd_create("openflip-media", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    void *at = MAP_FAILED;
    if (l->memory >= 0 && !ftruncate(l->memory, MEDIA_MEMORY) && !fcntl(l->memory, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL))
        at = mmap(NULL, MEDIA_MEMORY, PROT_READ, MAP_SHARED, l->memory, 0);
    if (at != MAP_FAILED) l->shared = at;
    else if (l->memory >= 0) close(l->memory), l->memory = -1;
    return l->shared;
}

static int call(const char *path)
{
#ifdef OPENFLIP_PC
    // Without systemd the program is started here.
    const char *program = getenv("OPENFLIP_MEDIA");
    int ends[2];
    if (program && !socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, ends)) {
        pid_t child = fork();
        if (!child) {
            dup2(ends[1], STDIN_FILENO);
            execl(program, program, "--unconfined", NULL);
            _exit(127);
        }
        close(ends[1]);
        return ends[0];
    }
#endif
    struct sockaddr_un peer = { .sun_family = AF_UNIX };
    strcpy(peer.sun_path, path);
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd >= 0 && !connect(fd, (struct sockaddr *)&peer, sizeof peer)) return fd;
    if (fd >= 0) close(fd);
    return -1;
}

bool media_line_open(struct media_line *l, bool film)
{
    struct media_ask hello = { .what = MEDIA_HELLO };
    if (l->fd >= 0) return true;
    bool ready = share(l);
    if (ready && film) l->fd = call(MEDIA_FILM_SOCKET);
    if (ready && l->fd < 0) l->fd = call(MEDIA_SOCKET);
    if (l->fd >= 0 && media_line_ask(l, &hello, l->memory)) return true;
    media_line_close(l);
    return false;
}

int media_line_hear(struct media_line *l, struct media_answer *a)
{
    ssize_t n = l->fd < 0 ? 0 : recv(l->fd, a, sizeof *a, MSG_DONTWAIT | MSG_TRUNC);
    if (l->fd < 0 || (n < 0 && (errno == EAGAIN || errno == EINTR))) return 0;
    a->title[sizeof a->title - 1] = a->by[sizeof a->by - 1] = 0;
    return n == (ssize_t)sizeof *a ? 1 : -1;
}

void media_line_close(struct media_line *l)
{
    if (l->fd >= 0) close(l->fd);
    l->fd = -1;
}

void media_line_forget(struct media_line *l)
{
    media_line_close(l);
    if (l->shared) munmap(l->shared, MEDIA_MEMORY);
    if (l->memory >= 0) close(l->memory);
    l->shared = NULL;
    l->memory = -1;
}

enum media_state media_line_state(int result)
{
    return result == MEDIA_OK ? MEDIA_SHOWN : result == MEDIA_LOCKED ? MEDIA_PASSWORD_NEEDED :
        result == MEDIA_TOO_LARGE ? MEDIA_LARGE : result == MEDIA_STRANGE ? MEDIA_UNKNOWN : MEDIA_UNREADABLE;
}

int media_line_file(const char *path)
{
    struct stat info;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY);
    if (fd < 0 || (!fstat(fd, &info) && S_ISREG(info.st_mode))) return fd;
    close(fd);
    return -1;
}

char *media_line_text(const void *from, int size)
{
    char *to = malloc((size_t)size + 1);
    int n = 0;
    if (to) memcpy(to, from, (size_t)size); // First a copy, which can't change any more
    for (int i = 0; to && i < size;) {
        const uint8_t *c = (const uint8_t *)to + i;
        int bytes = *c < 0x80 ? 1 : *c >= 0xC2 && *c < 0xE0 ? 2 : *c >= 0xE0 && *c < 0xF0 ? 3 : *c >= 0xF0 && *c < 0xF5 ? 4 : 0;
        bool fine = bytes && i + bytes <= size && (bytes > 1 || *c == '\n' || *c == '\t' || (*c >= ' ' && *c != 0x7F));
        for (int k = 1; fine && k < bytes; ++k) fine = (c[k] & 0xC0) == 0x80;
        if (fine) memmove(to + n, c, (size_t)bytes), n += bytes;
        i += fine ? bytes : 1;
    }
    if (to) to[n] = 0;
    return to;
}
