/* How fast the browser is on this phone, drawn by the processor and by the GPU. It
 * starts the installed browser without a screen, without a network and with a page
 * of its own, and scrolls it. As root, with the browser closed:
 *
 *   openflip-web-speed                    both, a minute and a half each
 *   openflip-web-speed processor | gpu    only one
 *   openflip-web-speed start              how long until a small page is there, and what
 *                                         each process did until then: first with nothing
 *                                         of it in memory, then again, then with only its
 *                                         files read. By the GPU if the phone has it
 *   openflip-web-speed look PAGE FOLDER [WAY...]
 *                                         what the GPU draws of a page (a file without
 *                                         others) that the processor draws otherwise,
 *                                         also with settings that go around parts of
 *                                         its driver, or only with the ways you name.
 *                                         Keeps the pictures in the folder
 *
 * To try a setting of WebKit or Mesa put it before the program's name: whatever
 * starts with WEBKIT_, MESA_, FD_, IR3_, JSC_ or GST_ goes on to the browser. */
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
#ifndef NODE
#define NODE "/dev/dri/renderD128"
#endif
enum { STEPS = 40, HELD_MS = 6000, QUIET_MS = 300, LOST_MS = 5000, START_MS = 30000 };

static uint16_t picture[WEB_PIXELS];
static int pictures, link_fd, height, file;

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
        if (!strncmp(*e, "WEBKIT_", 7) || !strncmp(*e, "MESA_", 5) || !strncmp(*e, "FD_", 3) ||
            !strncmp(*e, "IR3_", 4) || !strncmp(*e, "JSC_", 4) || !strncmp(*e, "GST_", 4)) all[n++] = *e;
    FILE *f = fopen("/etc/openflip-web.env", "re");
    while (f && n < 255 && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        if (*line >= 'A' && *line <= 'Z') all[n++] = strdup(line);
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
    for (double end = now() + wait; ;) {
        double left = end - now();
        struct pollfd peer = { .fd = link_fd, .events = POLLIN };
        if (left <= 0 || poll(&peer, 1, (int)left + 1) <= 0) { if (left <= 0) return false; continue; }
        switch (web_receive(link_fd, picture, &height, text, &size, &file)) {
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

static pid_t open_browser(bool gpu)
{
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair)) return -1;
    mkdir(GROUP, 0755);
    put(GROUP "memory.max", "320M");
    pictures = 0;
    link_fd = pair[0];
    pid_t child = fork();
    if (!child) browser(pair[1], gpu);
    close(pair[1]);
    send(link_fd, "saved", 5, MSG_NOSIGNAL);
    return child;
}

static bool close_browser(pid_t child)
{
    bool good = true;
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

static bool measure(bool gpu)
{
    printf("Drawn by the %s\n", gpu ? "GPU" : "processor");
    double start = now();
    pid_t child = open_browser(gpu);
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
        // Files count for whoever read them first, so only the other two can be compared.
        printf("  of it own, shared with the GPU, files %3.0f MiB, %.0f, %.0f\n", number(GROUP "memory.stat", "anon ") / 1048576,
               number(GROUP "memory.stat", "shmem ") / 1048576, (number(GROUP "memory.stat", "file ") - number(GROUP "memory.stat", "shmem ")) / 1048576);
    }
    return close_browser(child) && good;
}

/* The system's files that the browser's processes have in their memory. */
static char files[256][192];
static int filed;
static void keep_files(int pid)
{
    char path[64], line[512];
    snprintf(path, sizeof path, "/proc/%d/maps", pid);
    FILE *maps = fopen(path, "re");
    while (maps && fgets(line, sizeof line, maps)) {
        char *file = strstr(line, "/usr/");
        int i = 0;
        if (!file || filed == sizeof files / sizeof *files || strlen(file) > sizeof *files) continue;
        file[strcspn(file, "\n")] = 0;
        while (i < filed && strcmp(files[i], file)) i++;
        if (i == filed) strcpy(files[filed++], file);
    }
    if (maps) fclose(maps);
}

/* Reads them all once, as a service could do it long before anybody opens a tool. */
static void read_files(void)
{
    static char part[1 << 17];
    double start = now(), total = 0;
    for (int i = 0; i < filed; i++) {
        int fd = open(files[i], O_RDONLY | O_CLOEXEC);
        for (ssize_t n; fd >= 0 && (n = read(fd, part, sizeof part)) > 0;) total += (double)n;
        if (fd >= 0) close(fd);
    }
    printf("Read its %d files, %.1f MiB, in %.0f ms\n", filed, total / (1 << 20), now() - start);
}

/* A process's memory that isn't a file's, in MiB. Only this part can't be dropped and read again. */
static double own_memory(int pid)
{
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/status", pid);
    return number(path, "RssAnon:") / 1024;
}

/* What each of the browser's processes has done since `start`, as /proc tells it. */
static void processes(double start)
{
    FILE *list = fopen(GROUP "cgroup.procs", "re");
    printf("  %-18s %7s %6s %7s %10s %8s %11s\n", "", "began", "user", "kernel", "from disk", "memory", "not files");
    for (int pid; list && fscanf(list, "%d", &pid) == 1;) {
        char path[64], text[1024], name[256] = "";
        unsigned long faults = 0, user = 0, kernel = 0, pages = 0;
        unsigned long long began = 0;
        snprintf(path, sizeof path, "/proc/%d/cmdline", pid);
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        ssize_t n = read(fd, name, sizeof name - 1);
        close(fd);
        snprintf(path, sizeof path, "/proc/%d/stat", pid);
        fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        n = read(fd, text, sizeof text - 1);
        close(fd);
        if (n <= 0) continue;
        text[n] = 0;
        char *rest = strrchr(text, ')'), *base = strrchr(name, '/');
        if (!rest || sscanf(rest + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %lu %*u %lu %lu %*d %*d %*d %*d %*d %*d %llu %*u %lu",
                            &faults, &user, &kernel, &began, &pages) != 5) continue;
        keep_files(pid);
        printf("  %-18.18s %4.0f ms %6lu %7lu %6lu times %4lu MiB %7.1f MiB\n", base ? base + 1 : name, (double)began * 10 - start, user * 10, kernel * 10, faults,
               pages >> 8, own_memory(pid));
    }
    if (list) fclose(list);
}

static bool begin(bool gpu, const char *name)
{
    struct timespec t;
    clock_gettime(CLOCK_BOOTTIME, &t); /* a process's start is counted in this one */
    double boot = (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6, start = now(), disk = number("/proc/vmstat", "pgpgin ");
    pid_t child = open_browser(gpu);
    bool good = next(START_MS);
    double took = now() - start;
    printf("%s, drawn by the %s: the first picture after %.0f ms, %.1f MiB read\n", name, gpu ? "GPU" : "processor", took,
           (number("/proc/vmstat", "pgpgin ") - disk) / 1024);
    if (good) processes(boot);
    return close_browser(child) && good;
}

/* Each way around a part of the driver, with the processor first. */
static const struct { const char *name, *set, *to; } ways[] = {
    { "processor", NULL, NULL }, { "gpu", NULL, NULL },
    { "cpu-tiles", "WEBKIT_SKIA_ENABLE_CPU_RENDERING", "1" }, /* the GPU only puts layers together */
    { "texmap", "WEBKIT_USE_SKIA_FOR_COMPOSITION", "0" },     /* the older way to do that */
    { "inorder", "FD_MESA_DEBUG", "inorder" }, { "flush", "FD_MESA_DEBUG", "flush" }, { "nobin", "FD_MESA_DEBUG", "nobin" },
    { "noblit", "FD_MESA_DEBUG", "noblit" }, { "noscis", "FD_MESA_DEBUG", "noscis" }, { "dirty", "FD_MESA_DEBUG", "dclear,ddraw" },
    { "nofp16", "FD_MESA_DEBUG", "nofp16" }, { "nouboopt", "IR3_SHADER_DEBUG", "nouboopt" },
};

static bool look(const char *folder, char **only)
{
    enum { ACROSS = 4, DOWN = 5, FAR = 24 }; /* effects.html's fields, and what counts as another colour, of 255 */
    static uint16_t right[WEB_PIXELS];
    bool good = true;
    mkdir(folder, 0755);
    printf("%-10s wrong pixels in each field, left to right and down\n", "");
    for (size_t w = 0; w < sizeof ways / sizeof *ways; w++) {
        char path[512], head[32];
        char **wanted = only;
        while (*wanted && strcmp(*wanted, ways[w].name)) wanted++;
        if (w && *only && !*wanted) continue;
        if (ways[w].set) setenv(ways[w].set, ways[w].to, 1);
        pid_t child = open_browser(w > 0);
        bool came = next(START_MS);
        if (came) for (double start = now(); now() - start < 30000 && next(3000);) {}
        if (ways[w].set) unsetenv(ways[w].set);
        bool ended = close_browser(child);
        printf("%-10s", ways[w].name);
        if (!came || !ended) { puts(" no picture"); good = false; if (!w) return false; continue; }
        snprintf(path, sizeof path, "%s/%s.ppm", folder, ways[w].name);
        FILE *f = fopen(path, "we");
        snprintf(head, sizeof head, "P6 %d %d 255\n", WEB_WIDTH, height);
        if (f) fputs(head, f);
        int wrong[DOWN][ACROSS] = { 0 };
        for (int i = 0; i < WEB_WIDTH * height; i++) {
            int p = picture[i], q = w ? right[i] : p, rgb[] = { (p >> 11) * 255 / 31, (p >> 5 & 63) * 255 / 63, (p & 31) * 255 / 31 };
            if (f) for (int c = 0; c < 3; c++) fputc(rgb[c], f);
            wrong[i / WEB_WIDTH * DOWN / height][i % WEB_WIDTH * ACROSS / WEB_WIDTH] += abs(rgb[0] - (q >> 11) * 255 / 31) > FAR ||
                abs(rgb[1] - (q >> 5 & 63) * 255 / 63) > FAR || abs(rgb[2] - (q & 31) * 255 / 31) > FAR;
        }
        if (f && fclose(f)) fprintf(stderr, "openflip-web-speed: %s isn't complete\n", path);
        if (!w) memcpy(right, picture, sizeof right);
        for (int y = 0; y < DOWN; y++) for (int x = 0; x < ACROSS; x++) printf("%s%4d", x ? "" : " |", wrong[y][x]);
        puts("");
    }
    return good;
}

static char *whole(const char *path)
{
    static char text[1 << 20];
    FILE *f = fopen(path, "re");
    size_t n = f ? fread(text, 1, sizeof text - 1, f) : 0;
    if (f) fclose(f);
    return n ? text : NULL;
}

int main(int argc, char **argv)
{
    bool gpu = argc < 2 || !strcmp(argv[1], "gpu"), own = argc < 2 || !strcmp(argv[1], "processor"), looks = argc >= 4 && !strcmp(argv[1], "look"),
         starts = argc == 2 && !strcmp(argv[1], "start");
    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGPIPE, SIG_IGN);
    if (!looks && !starts && (argc > 2 || (!gpu && !own))) {
        fprintf(stderr, "Usage: openflip-web-speed [processor | gpu | start | look PAGE FOLDER [WAY...]]\n");
        return 2;
    }
    const char *shown = looks ? whole(argv[2]) : starts ? "<!DOCTYPE html><title>Small</title><p>A small page" : page;
    if (!shown) { fprintf(stderr, "openflip-web-speed: can't read %s\n", argv[2]); return 1; }
    int user = id("/etc/passwd", "ofweb", 2);
    mkdir(PLACE, 0700);
    if (user <= 0 || chown(PLACE, (uid_t)user, (gid_t)id("/etc/passwd", "ofweb", 3)) || !put(PLACE "/page.html", shown)) {
        fprintf(stderr, "openflip-web-speed: run it as root on a phone with the browser\n");
        return 1;
    }
    if ((gpu || looks || starts) && access(NODE, F_OK) && system("modprobe msm && udevadm settle -t 3"))
        fprintf(stderr, "openflip-web-speed: this kernel has no driver for the GPU\n");
    bool node = !access(NODE, F_OK), good = looks ? look(argv[3], argv + 4) : !own || measure(false);
    if (starts) {
        sync();
        put("/proc/sys/vm/drop_caches", "3");
        good = begin(node, "Nothing in memory");
        good &= begin(node, "Again");
        put("/proc/sys/vm/drop_caches", "3");
        read_files();
        good &= begin(node, "With its files read before");
    }
    if (gpu) good &= node && measure(true);
    puts(good ? "OPENFLIP_WEB_SPEED_OK" : "OPENFLIP_WEB_SPEED_FAIL");
    return !good;
}
