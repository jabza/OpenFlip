/* How fast the browser is on this phone, drawn by the processor and by the GPU. It
 * starts the installed browser without a screen, without a network and with a page
 * of its own, and scrolls it. As root, with the browser closed:
 *
 *   openflip-web-speed                    both, a minute and a half each
 *   openflip-web-speed processor | gpu    only one
 *
 * To try a setting of WebKit or Mesa put it before the program's name: whatever
 * starts with WEBKIT_, MESA_, FD_ or GST_ goes on to the browser. */
#define _GNU_SOURCE
#include "../web/client.h"
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>

static const char page[] =
#include "speed-page.h"
;
#ifndef HOST
#define HOST "/usr/bin/openflip-web-host"
#endif
#ifndef GROUP
#define GROUP "/sys/fs/cgroup/openflip-web-speed/"
#endif
#define PLACE "/run/openflip-web-speed"
#define NODE "/dev/dri/renderD128"
enum { STEPS = 40, HELD_MS = 6000, QUIET_MS = 300, LOST_MS = 5000, START_MS = 90000 };

static uint16_t picture[WEB_PIXELS];
static int pictures, link_fd;

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

static bool put(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    bool good = fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text);
    if (fd >= 0) close(fd);
    return good;
}

/* The number after `name` in a file, or the first one without a name. */
static double number(const char *path, const char *name)
{
    char text[2048];
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t n = fd < 0 ? -1 : read(fd, text, sizeof text - 1);
    if (fd >= 0) close(fd);
    if (n <= 0) return 0;
    text[n] = 0;
    const char *found = *name ? strstr(text, name) : text;
    return found ? strtod(found + strlen(name), NULL) : 0;
}

static double used(void) { return number(GROUP "cpu.stat", "usage_usec ") / 1e3; }

/* The number in a field of a line of /etc/passwd or /etc/group. */
static int id(const char *file, const char *name, int field)
{
    char line[512];
    int found = -1;
    FILE *f = fopen(file, "re");
    while (f && fgets(line, sizeof line, f)) {
        size_t n = strlen(name);
        if (strncmp(line, name, n) || line[n] != ':') continue;
        char *at = line;
        for (int i = 0; i < field && at; i++) { at = strchr(at, ':'); if (at) at++; }
        if (at) found = atoi(at);
        break;
    }
    if (f) fclose(f);
    return found;
}

static void browser(int fd, bool gpu)
{
    extern char **environ;
    int user = id("/etc/passwd", "ofweb", 2), group = id("/etc/passwd", "ofweb", 3), render = id("/etc/group", "render", 2);
    char *all[256] = { "HOME=" PLACE, "XDG_RUNTIME_DIR=" PLACE, "PATH=/usr/bin:/usr/sbin", "OPENFLIP_SAVED_PAGE=" PLACE "/page.html" }, line[512];
    int n = 4;
    if (gpu) all[n++] = "OPENFLIP_WEB_RENDER_NODE=" NODE;
    for (char **e = environ; *e && n < 200; e++)
        if (!strncmp(*e, "WEBKIT_", 7) || !strncmp(*e, "MESA_", 5) || !strncmp(*e, "FD_", 3) || !strncmp(*e, "GST_", 4)) all[n++] = *e;
    FILE *f = fopen("/etc/openflip-web.env", "re");
    while (f && n < 255 && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        if (*line >= 'A' && *line <= 'Z' && strncmp(line, "GST_REGISTRY=", 13)) all[n++] = strdup(line);
    }
    char me[16];
    snprintf(me, sizeof me, "%d", (int)getpid());
    gid_t groups[] = { (gid_t)render };
    if (user <= 0 || group <= 0 || !put(GROUP "cgroup.procs", me) || setgroups(render > 0, groups) || setgid((gid_t)group) || setuid((uid_t)user) ||
        dup2(fd, 0) || chdir(PLACE)) _exit(9);
    execve(HOST, (char *[]){ HOST, NULL }, all);
    _exit(9);
}

/* True when a picture came. False after `wait` ms without one, or at the browser's end. */
static bool next(double wait)
{
    static char text[WEB_TEXT_MAX];
    size_t size;
    int rows;
    for (double end = now() + wait; ;) {
        double left = end - now();
        struct pollfd peer = { .fd = link_fd, .events = POLLIN };
        if (left <= 0 || poll(&peer, 1, (int)left + 1) <= 0) { if (left <= 0) return false; continue; }
        switch (web_receive(link_fd, picture, &rows, text, &size)) {
        case WEB_PICTURE: pictures++; return true;
        case WEB_TEXT:
            if (*text == 'r' && send(link_fd, "v" WEB_PAGE_SIZE, sizeof "v" WEB_PAGE_SIZE - 1, MSG_NOSIGNAL) > 0)
                send(link_fd, "oabout:blank", 12, MSG_NOSIGNAL);
            if (*text == 'x') printf("  the page ended with the sign %c\n", size > 1 ? text[1] : ' ');
            break;
        case WEB_WAIT: break;
        default: return false;
        }
    }
}

static void quiet(double ms) { while (next(ms)); }
static int larger(const void *a, const void *b) { return *(const double *)a > *(const double *)b ? 1 : -1; }

static bool measure(bool gpu)
{
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair)) return false;
    mkdir(GROUP, 0755);
    put(GROUP "memory.max", "320M");
    printf("Drawn by the %s\n", gpu ? "GPU" : "processor");
    pictures = 0;
    link_fd = pair[0];
    double start = now();
    pid_t child = fork();
    if (!child) browser(pair[1], gpu);
    close(pair[1]);
    send(link_fd, "saved", 5, MSG_NOSIGNAL);
    bool good = next(START_MS);
    if (!good) printf("  no picture came\n");
    else {
        printf("  the first picture after          %7.0f ms\n", now() - start);
        quiet(2000);
        printf("  the whole page after             %7.0f ms\n", now() - start - 2000);
        double took[STEPS], busy = used();
        int seen = 0;
        for (int i = 0; i < STEPS; i++) { /* down the page and up again */
            double at = now();
            if (!web_send_key(link_fd, i < STEPS / 2 ? HS_DIGIT_8 : HS_DIGIT_2)) break;
            if (next(LOST_MS)) took[seen++] = now() - at;
            quiet(QUIET_MS);
        }
        busy = used() - busy;
        qsort(took, (size_t)seen, sizeof *took, larger);
        good = seen > STEPS / 2;
        if (seen) printf("  from a key to its picture        %7.0f ms, at worst %.0f\n", took[seen / 2], took[seen - 1]);
        printf("  processor time for such a step   %7.0f ms\n", busy / STEPS);
        busy = used();
        pictures = 0;
        double held = now(), last = 0;
        for (int i = 0; now() - held < HELD_MS; i++) {
            if (now() - last >= 100) { last = now(); web_send_key(link_fd, i / 400 % 2 ? HS_DIGIT_2 : HS_DIGIT_8); }
            next(100 - (now() - last));
        }
        double all = now() - held;
        printf("  pictures while a key is held     %7.1f a second, the processor is %.0f%% busy of 200%%\n", pictures * 1e3 / all, (used() - busy) * 100 / all);
        printf("  memory, and the most so far      %7.0f MiB, %.0f\n", number(GROUP "memory.current", "") / 1048576, number(GROUP "memory.peak", "") / 1048576);
    }
    close(link_fd);
    int status = 0;
    for (int i = 0; i < 50 && waitpid(child, &status, WNOHANG) == 0; i++) {
        if (i == 30) put(GROUP "cgroup.kill", "1");
        usleep(100000);
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 3) { good = false; printf("  the GPU went wrong, so the page went on without it\n"); }
    else if (WIFEXITED(status) && WEXITSTATUS(status)) { good = false; printf("  the browser ended with %d\n", WEXITSTATUS(status)); }
    put(GROUP "cgroup.kill", "1");
    for (int i = 0; i < 20 && rmdir(GROUP) && errno == EBUSY; i++) usleep(100000);
    return good;
}

int main(int argc, char **argv)
{
    bool gpu = argc < 2 || !strcmp(argv[1], "gpu"), own = argc < 2 || !strcmp(argv[1], "processor");
    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGPIPE, SIG_IGN);
    if (argc > 2 || (!gpu && !own)) {
        fprintf(stderr, "Usage: openflip-web-speed [processor | gpu]\n");
        return 2;
    }
    int user = id("/etc/passwd", "ofweb", 2);
    mkdir(PLACE, 0700);
    if (user <= 0 || chown(PLACE, (uid_t)user, (gid_t)id("/etc/passwd", "ofweb", 3)) || !put(PLACE "/page.html", page)) {
        fprintf(stderr, "openflip-web-speed: run it as root on a phone with the browser\n");
        return 1;
    }
    bool good = !own || measure(false);
    if (gpu) {
        if (access(NODE, F_OK) && system("modprobe msm && udevadm settle -t 3")) fprintf(stderr, "openflip-web-speed: this kernel has no driver for the GPU\n");
        good &= !access(NODE, F_OK) && measure(true);
    }
    puts(good ? "OPENFLIP_WEB_SPEED_OK" : "OPENFLIP_WEB_SPEED_FAIL");
    return !good;
}
