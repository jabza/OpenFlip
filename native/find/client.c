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

static int link_fd = -1;
static bool failed;

void find_ask(char what, bool here, double latitude, double longitude, const char *language, const char *words)
{
    if (link_fd >= 0) close(link_fd);
    link_fd = -1;
    failed = false;
    if (!*words && what != 'a') return;
    char packet[FIND_ASK_MAX], at[40] = "";
    if (here) snprintf(at, sizeof at, "%.5f %.5f", latitude, longitude);
    int n = snprintf(packet, sizeof packet, "%c\n%s\n%s\n%s", what, at, language, words);
    struct sockaddr_un peer = { .sun_family = AF_UNIX, .sun_path = FIND_AT };
    link_fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    failed = n >= (int)sizeof packet || link_fd < 0 || connect(link_fd, (struct sockaddr *)&peer, sizeof peer) ||
             send(link_fd, packet, (size_t)n, MSG_NOSIGNAL) != n;
}

enum find_state find_look(char **answer)
{
    static char packet[FIND_ANSWER_MAX + 1];
    if (link_fd < 0 && !failed) return FIND_NOTHING;
    ssize_t n = failed ? 0 : recv(link_fd, packet, sizeof packet - 1, MSG_DONTWAIT);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return FIND_BUSY;
    if (link_fd >= 0) close(link_fd);
    link_fd = -1;
    failed = false;
    packet[n > 0 ? n : 0] = 0;
    *answer = packet + 3;
    return strncmp(packet, "ok\n", 3) ? FIND_FAILED : FIND_DONE;
}
