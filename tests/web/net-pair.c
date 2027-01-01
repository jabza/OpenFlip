// A throwaway ARM-only test pair on QEMU's isolated Ethernet socket.
// The fixture answers one exact A question and one fixed TCP exchange.
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "OPENFLIP_NET_FAIL %d\n", __LINE__); return 1; } } while (0)
static const char request[] = "OpenFlip probe\n", reply[] = "OpenFlip echo\n";
enum { ECHO_PORT = 9080 };

static int bind_socket(int type, uint16_t port)
{
    int fd = socket(AF_INET, type, 0);
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(port) };
    addr.sin_addr.s_addr = inet_addr("192.0.2.2");
    if (fd < 0 || bind(fd, (struct sockaddr *)&addr, sizeof(addr))) return -1;
    return fd;
}

static int dns_answer(int fd)
{
    uint8_t packet[512];
    static const uint8_t question[] = "\004echo\010openflip\004test\000\000\001\000\001";
    static const uint8_t answer[] = {
        0xc0, 0x0c, 0, 1, 0, 1, 0, 0, 0, 1, 0, 4, 192, 0, 2, 2
    };
    struct sockaddr_in src;
    socklen_t len = sizeof(src);
    ssize_t n = recvfrom(fd, packet, sizeof(packet), 0, (struct sockaddr *)&src, &len);
    size_t offset = 12 + sizeof(question) - 1;
    if (n < 0) return -1;
    if ((size_t)n < offset || src.sin_addr.s_addr != inet_addr("192.0.2.15") ||
        packet[4] || packet[5] != 1 || memcmp(packet + 12, question, sizeof(question) - 1))
        return 0;
    packet[2] = 0x85; packet[3] = 0;
    memset(packet + 6, 0, 6);
    packet[7] = 1;
    memcpy(packet + offset, answer, sizeof(answer));
    n = sendto(fd, packet, offset + sizeof(answer), 0, (struct sockaddr *)&src, len);
    return n == (ssize_t)(offset + sizeof(answer)) ? 1 : -1;
}

static int fixture(void)
{
    int dns = bind_socket(SOCK_DGRAM, 53), tcp = bind_socket(SOCK_STREAM, ECHO_PORT);
    CHECK(dns >= 0 && tcp >= 0 && !listen(tcp, 1));
    struct pollfd fds[] = { { .fd = dns, .events = POLLIN }, { .fd = tcp, .events = POLLIN } };
    int resolved = 0;
    puts("OPENFLIP_NET_READY");
    for (;;) {
        CHECK(poll(fds, 2, 90000) > 0);
        if (fds[0].revents & POLLIN) {
            int result = dns_answer(dns);
            CHECK(result >= 0);
            resolved |= result;
        }
        if (fds[1].revents & POLLIN) break;
    }
    struct sockaddr_in src;
    socklen_t len = sizeof(src);
    int fd = accept(tcp, (struct sockaddr *)&src, &len);
    CHECK(resolved && fd >= 0 && src.sin_addr.s_addr == inet_addr("192.0.2.15"));
    char msg[sizeof(request) - 1];
    CHECK(recv(fd, msg, sizeof(msg), MSG_WAITALL) == (ssize_t)sizeof(msg));
    CHECK(!memcmp(msg, request, sizeof(msg)));
    CHECK(send(fd, reply, sizeof(reply) - 1, MSG_NOSIGNAL) == (ssize_t)sizeof(reply) - 1);
    CHECK(!shutdown(fd, SHUT_WR));
    CHECK(!recv(fd, msg, sizeof(msg), 0));
    close(fd); close(dns); close(tcp);
    puts("OPENFLIP_NET_FIXTURE_OK");
    return 0;
}

static int client(void)
{
    struct addrinfo *list, hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM };
    CHECK(!getaddrinfo("echo.openflip.test.", NULL, &hints, &list));
    CHECK(list && !list->ai_next && list->ai_addrlen == sizeof(struct sockaddr_in));
    struct sockaddr_in *addr = (struct sockaddr_in *)list->ai_addr;
    CHECK(addr->sin_addr.s_addr == inet_addr("192.0.2.2"));
    addr->sin_port = htons(ECHO_PORT);
    puts("OPENFLIP_NET_DNS_OK");
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(fd >= 0 && !connect(fd, list->ai_addr, list->ai_addrlen));
    freeaddrinfo(list);
    CHECK(send(fd, request, sizeof(request) - 1, MSG_NOSIGNAL) == (ssize_t)sizeof(request) - 1);
    char msg[sizeof(reply) - 1];
    CHECK(recv(fd, msg, sizeof(msg), MSG_WAITALL) == (ssize_t)sizeof(msg));
    CHECK(!memcmp(msg, reply, sizeof(msg)));
    close(fd);
    puts("OPENFLIP_NET_TCP_OK");
    return 0;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    CHECK(argc == 2 && getuid() == 988 && geteuid() == 988);
    alarm(100);
    if (!strcmp(argv[1], "fixture")) return fixture();
    if (!strcmp(argv[1], "client")) return client();
    return 2;
}
