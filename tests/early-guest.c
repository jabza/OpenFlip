/* Both ends of tests/early-init.py inside QEMU.
 * As systemd: say what the early start left behind, do one thing, switch off.
 * With -DUSB, as /init: a USB controller and host in software, so that the
 * real early start, behind it as /early, talks to the real gadget driver. The
 * host's serial port is passed on to the test over TCP. */
#define _GNU_SOURCE
#include "early.h"
#include <arpa/inet.h>
#include <net/if.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <termios.h>
#include <time.h>

static char cmdline[2048];

static const char *slurp(const char *path, char *out, size_t size)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t n = fd < 0 ? -1 : read(fd, out, size - 1);
    if (fd >= 0) close(fd);
    out[n > 0 ? n : 0] = 0;
    if (n <= 0) return "-";
    out[strcspn(out, "\n")] = 0;
    return out;
}

#ifdef USB
static void load(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0 || syscall(SYS_finit_module, fd, "", 0)) perror(path);
    close(fd);
}

static int network(unsigned port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct ifreq request = {.ifr_name = "eth0"};
    struct sockaddr_in *address = (struct sockaddr_in *)&request.ifr_addr;
    address->sin_family = AF_INET;
    address->sin_addr.s_addr = inet_addr("10.0.2.15");
    if (ioctl(fd, SIOCSIFADDR, &request)) perror("address");
    request.ifr_flags = IFF_UP | IFF_RUNNING;
    if (ioctl(fd, SIOCSIFFLAGS, &request)) perror("up");
    struct sockaddr_in peer = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = inet_addr("10.0.2.2")};
    for (int i = 0; i < 100; ++i, usleep(100000))
        if (!connect(fd, (struct sockaddr *)&peer, sizeof peer)) return fd;
    perror("connect");
    return -1;
}

static void pass(int from, int to)
{
    static char data[65536];
    ssize_t n = read(from, data, sizeof data);
    if (n <= 0) _exit(0);
    for (ssize_t at = 0; at < n;) {
        ssize_t put = write(to, data + at, n - at);
        if (put <= 0) _exit(0);
        at += put;
    }
}

int main(void)
{
    load("/dummy_hcd.ko");
    load("/cdc-acm.ko");
    if (fork()) {
        execl("/early", "/init", (char *)NULL);
        return 1;
    }
    int tty;
    while ((tty = open("/dev/ttyACM0", O_RDWR | O_NOCTTY)) < 0) usleep(50000);
    struct termios raw;
    tcgetattr(tty, &raw);
    cfmakeraw(&raw);
    tcsetattr(tty, TCSANOW, &raw);
    usleep(200000);    /* what came before this was changed and echoed */
    tcflush(tty, TCIFLUSH);
    slurp("/proc/cmdline", cmdline, sizeof cmdline);    /* gone after the switch, so now */
    char *port = strstr(cmdline, "test.port=");
    int net = port ? network(atoi(port + 10)) : -1;
    struct pollfd both[2] = {{.fd = tty, .events = POLLIN}, {.fd = net, .events = POLLIN}};
    while (poll(both, 2, -1) > 0)
        for (int i = 0; i < 2; ++i)
            if (both[i].revents) pass(both[i].fd, both[!i].fd);
    return 0;
}
#else
static void mounted(const char *path, char out[256])
{
    char line[512], where[128], type[32], options[256];
    FILE *list = fopen("/proc/mounts", "r");
    strcpy(out, "none");
    while (list && fgets(line, sizeof line, list))
        if (sscanf(line, "%*s %127s %31s %255s", where, type, options) == 3 && !strcmp(where, path))
            snprintf(out, 256, "%s,%.200s", type, options);
    if (list) fclose(list);
}

static void console(void)
{
    char text[64] = "";
    int fd = open("/dev/ttyGS0", O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (fd < 0) perror("ttyGS0");
    struct termios settings;
    tcgetattr(fd, &settings);
    settings.c_lflag = ICANON;
    tcsetattr(fd, TCSANOW, &settings);
    dprintf(fd, "TEST_SHELL\n");
    ssize_t n = read(fd, text, sizeof text - 1);
    text[n > 0 ? n : 0] = 0;
    text[strcspn(text, "\n")] = 0;
    printf("TEST console=%s\n", text);
}

int main(void)
{
    char a[256], b[256];
    struct statvfs fs;
    struct stat st;
    if (getpid() != 1) return 2;
    setvbuf(stdout, NULL, _IONBF, 0);
    slurp("/proc/cmdline", cmdline, sizeof cmdline);
    for (const char *const *path = (const char *const[]){"/", "/var", "/run", "/dev", "/sys", NULL}; *path; ++path) {
        mounted(*path, a);
        printf("TEST %s=%s\n", *path, a);
    }
    statvfs("/var", &fs);
    printf("TEST size=%llu\n", (unsigned long long)fs.f_blocks * fs.f_frsize);
    printf("TEST keep=%s\n", slurp("/var/lib/openflip/keep", a, sizeof a));
    printf("TEST failed=%s\n", slurp(DATA_FAILED, b, sizeof b));
    printf("TEST time=%lld\n", (long long)time(NULL));
    printf("TEST panic=%s\n", slurp("/proc/sys/kernel/panic", a, sizeof a));
    printf("TEST tmp=%o\n", stat("/var/tmp", &st) ? 0 : st.st_mode);
    printf("TEST init=%d\n", access("/init", F_OK));
    const char *action = strstr(cmdline, "test.do=");
    action = action ? action + 8 : "";
    int fd = -1;
    if (!strncmp(action, "keep", 4)) {
        fd = open("/var/lib/openflip/keep", O_WRONLY | O_CREAT, 0644);
        dprintf(fd, "mine\n");
    } else if (!strncmp(action, "mark", 4))    /* as openflip-device does when /var is in memory */
        printf("TEST mark=%d\n", data_reset_mark("/dev/" TEST_DATA, 1));
    else if (!strncmp(action, "usb", 3))
        console();
    if (fd >= 0) {
        fsync(fd);
        close(fd);
    }
    if (umount2("/var", 0)) perror("umount");
    puts("TEST_DONE");
    tcdrain(1);
    sync();
    reboot(RB_POWER_OFF);
    for (;;) pause();
}
#endif
