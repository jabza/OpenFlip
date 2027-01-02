// The shell's end of the socket in find.h.
#define _GNU_SOURCE
#include "find.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#ifndef FIND_AT
#define FIND_AT FIND_SOCKET
#endif

// Trains have a line of their own.
static struct line { int fd; bool failed; } lines[2] = { { .fd = -1 }, { .fd = -1 } };

static void send_to(struct line *l, const char *packet, int n)
{
    if (l->fd >= 0) close(l->fd);
    *l = (struct line){ .fd = -1 };
    if (!n) return;
    struct sockaddr_un peer = { .sun_family = AF_UNIX, .sun_path = FIND_AT };
    l->fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    l->failed = n >= FIND_ASK_MAX || l->fd < 0 || connect(l->fd, (struct sockaddr *)&peer, sizeof peer) ||
                send(l->fd, packet, (size_t)n, MSG_NOSIGNAL) != n;
}

static enum find_state look(struct line *l, char packet[FIND_ANSWER_MAX + 1], char **answer)
{
    if (l->fd < 0 && !l->failed) return FIND_NOTHING;
    ssize_t n = l->failed ? 0 : recv(l->fd, packet, FIND_ANSWER_MAX, MSG_DONTWAIT);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return FIND_BUSY;
    if (l->fd >= 0) close(l->fd);
    *l = (struct line){ .fd = -1 };
    packet[n > 0 ? n : 0] = 0;
    *answer = packet + 3;
    return strncmp(packet, "ok\n", 3) ? FIND_FAILED : FIND_DONE;
}

void find_ask(char what, bool here, double latitude, double longitude, const char *language, const char *words)
{
    char packet[FIND_ASK_MAX], at[40] = "";
    if (here) snprintf(at, sizeof at, "%.5f %.5f", latitude, longitude);
    send_to(&lines[0], packet, *words || what == 'a' ? snprintf(packet, sizeof packet, "%c\n%s\n%s\n%s", what, at, language, words) : 0);
}

enum find_state find_look(char **answer)
{
    static char packet[FIND_ANSWER_MAX + 1];
    return look(&lines[0], packet, answer);
}

void find_trains(const char *words)
{
    char packet[FIND_ASK_MAX];
    send_to(&lines[1], packet, *words ? snprintf(packet, sizeof packet, "t\n\nen\n%s", words) : 0);
}

enum find_state find_trains_look(char **answer)
{
    static char packet[FIND_ANSWER_MAX + 1];
    return look(&lines[1], packet, answer);
}
