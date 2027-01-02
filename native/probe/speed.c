/* How fast this phone is: processor, memory, compressed memory, storage and the
 * screen's bus. Needs nothing but the kernel. See docs/speed.md.
 *
 *   openflip-speed [FILE]   about 15 seconds. FILE is a large one to read
 *   openflip-speed screen   a test picture at every bus speed. The shell may go on
 *                           running: its picture comes back at the end
 *   openflip-speed camera   pictures per second from the rear camera
 *
 * It changes the processor's lowest speed, the light, the bus speed and how the
 * camera works for a moment and puts them back, also after Ctrl-C. It writes no file. */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64    // The storage has more than 2 GB.
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <linux/videodev2.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef MADV_PAGEOUT
#define MADV_PAGEOUT 21
#endif
#define POLICY "/sys/devices/system/cpu/cpufreq/policy0/"
#define SCREEN_HZ "/sys/module/panel_mipi_dbi/parameters/screen_hz"
#define SCREEN_SYNC "/sys/module/panel_mipi_dbi/parameters/screen_sync"
#define SCREEN_PAIRS "/sys/module/panel_mipi_dbi/parameters/screen_pairs"
#define SCREEN_US "/sys/module/panel_mipi_dbi/parameters/screen_us"
#define MIB (1024u * 1024)
#ifndef VIDEO_CLASS
#define VIDEO_CLASS "/sys/class/video4linux/"
#endif
#define CAMERA_SINGLE "/sys/module/msm8905_cam/parameters/single"

static volatile sig_atomic_t stop;

static void halt(int signal)
{
    (void)signal;
    stop = 1;
}

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;    /* ms */
}

/* ---- small files ---- */

static bool text(const char *path, char *out, size_t size)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t n = fd < 0 ? -1 : read(fd, out, size - 1);
    if (fd >= 0) close(fd);
    out[n > 0 ? n : 0] = 0;
    out[strcspn(out, "\n")] = 0;
    return n > 0;
}

static void show(const char *what, const char *path)
{
    char value[200];
    printf("%-24s %s\n", what, text(path, value, sizeof value) ? value : "none");
}

/* A setting this program borrows. */
static struct loan { char path[200], old[32]; } loans[8];
static unsigned loan_count;

static bool borrow(const char *path, long value)
{
    unsigned i = 0;
    while (i < loan_count && strcmp(loans[i].path, path)) ++i;
    if (i == loan_count) {
        if (i == sizeof loans / sizeof *loans || strlen(path) >= sizeof loans->path ||
            !text(path, loans[i].old, sizeof loans[i].old)) return false;
        strcpy(loans[i].path, path);
        ++loan_count;
    }
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    bool good = fd >= 0 && dprintf(fd, "%ld", value) > 0;
    if (fd >= 0) close(fd);
    return good;
}

static void give_back(void)
{
    while (loan_count) {
        struct loan *l = loans + --loan_count;
        int fd = open(l->path, O_WRONLY | O_CLOEXEC);
        if (fd < 0 || dprintf(fd, "%s", l->old) < 0) printf("could not restore %s to %s\n", l->path, l->old);
        if (fd >= 0) close(fd);
    }
}

/* ---- processor ---- */

/* Each addition waits for the one before it, so one takes one cycle. */
static __attribute__((noinline)) double mhz(unsigned thousands)
{
    unsigned x = 0;
    double start = now();
    for (unsigned i = 0; i < thousands * 10; ++i)
#ifdef __arm__
        __asm__ volatile(".rept 100\n add %0, %0, #1\n .endr" : "+r"(x));
#else
        for (volatile unsigned j = 0; j < 100; ++j) ++x;    /* on a PC any number will do */
#endif
    return thousands / (now() - start);
}

/* After a rest, as before a key press: when does it run at full speed again? */
static void wake(const char *name, double full)
{
    double sum = 0, worst = 0;
    enum { TIMES = 5 };
    for (int i = 0; i < TIMES && !stop; ++i) {
        usleep(400000);
        double start = now(), took = 0;
        while (mhz(100) < full * .9 && (took = now() - start) < 1000) { }
        sum += took;
        if (took > worst) worst = took;
    }
    printf("%-24s %.0f ms, at worst %.0f\n", name, sum / TIMES, worst);
}

static void processor(void)
{
    show("governor", POLICY "scaling_governor");
    show("speeds in kHz", POLICY "scaling_available_frequencies");
    show("lowest allowed", POLICY "scaling_min_freq");
    show("highest allowed", POLICY "scaling_max_freq");
    for (double end = now() + 500; now() < end;) mhz(1000);
    double full = mhz(200000);
    printf("%-24s %.0f MHz\n", "measured", full);
    char low[32];
    if (!text(POLICY "cpuinfo_min_freq", low, sizeof low)) return;
    /* The device service's two settings, screen dark and screen lit. */
    if (borrow(POLICY "scaling_min_freq", atol(low))) wake("full speed after a rest", full);
    if (borrow(POLICY "scaling_min_freq", 990000)) wake("the same, 990000 lowest", full);
    give_back();
}

/* ---- memory ---- */

static void memory(void)
{
    const size_t size = 8 * MIB;
    unsigned char *a = malloc(size), *b = malloc(size);
    if (!a || !b) exit(1);
    memset(a, 1, size);
    memset(b, 2, size);
    double start = now();
    for (int i = 0; i < 20; ++i) {
        memcpy(b, a, size);
        __asm__ volatile("" : : "r"(b) : "memory");
    }
    printf("%-24s %.0f MiB/s\n", "memory copy", 160e3 / (now() - start));
    start = now();
    for (int i = 0; i < 20; ++i) {
        memset(b, i, size);
        __asm__ volatile("" : : "r"(b) : "memory");
    }
    printf("%-24s %.0f MiB/s\n", "memory fill", 160e3 / (now() - start));
    /* A walk in which no cache and no prefetcher helps. */
    uint32_t *walk = (uint32_t *)(void *)a, lines = size / 64, at = 0;
    for (uint32_t i = 0; i < lines; ++i) walk[i * 16] = (i * 40503u + 7919u) % lines;
    start = now();
    for (int i = 0; i < 500000; ++i) at = walk[at * 16];
    __asm__ volatile("" : : "r"(at));
    printf("%-24s %.0f ns\n", "memory, one random read", (now() - start) * 2);
    free(a);
    free(b);
}

static void compressed(void)
{
    char line[200];
    FILE *f = fopen("/proc/swaps", "re");
    bool any = f && fgets(line, sizeof line, f) && fgets(line, sizeof line, f);
    if (f) fclose(f);
    printf("%-24s %s", "swap", any ? line : "NONE, a large page has no reserve\n");
    show("swappiness", "/proc/sys/vm/swappiness");
    show("page-cluster", "/proc/sys/vm/page-cluster");
    if (!any) return;
    /* Half noise, half zeros: about as compressible as a web page's memory. */
    const size_t size = 16 * MIB, step = 4096;
    unsigned char *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return;
    uint32_t noise = 1;
    for (size_t i = 0; i < size; i += 8) {
        noise = noise * 1664525 + 1013904223;
        memcpy(p + i, &noise, 4);
    }
    double start = now();
    if (madvise(p, size, MADV_PAGEOUT)) {
        printf("%-24s %s\n", "compressing", strerror(errno));
        return;
    }
    double out = now() - start;
    unsigned char present[16 * MIB / 4096];
    unsigned gone = 0, sum = 0;
    if (!mincore(p, size, present))
        for (size_t i = 0; i < sizeof present; ++i) gone += !(present[i] & 1);
    if (!gone) return;
    start = now();
    for (size_t i = 0; i < size; i += step) sum += p[i];
    double in = now() - start;
    __asm__ volatile("" : : "r"(sum));
    printf("%-24s %.0f us a page\n", "compressing", out * 1e3 / gone);
    printf("%-24s %.0f us a page\n", "getting it back", in * 1e3 / gone);
    munmap(p, size);
}

/* ---- storage ---- */

/* The storage by itself, without unpacking. In a RAM test the system's files lie in
 * memory, so reading those says nothing about it. What's read isn't looked at. */
static void chip(void)
{
    int fd = open("/dev/mmcblk0", O_RDONLY | O_DIRECT | O_CLOEXEC);
    off_t end = fd < 0 ? 0 : lseek(fd, 0, SEEK_END);
    void *buffer = NULL;
    if (end < (off_t)(512u * MIB) || posix_memalign(&buffer, 4096, MIB)) {
        printf("%-24s can't be read: %s\n", "storage itself", strerror(errno));
        goto out;
    }
    static const struct { const char *name; size_t bytes; int times; } way[] = {
        {"1 MiB at a time", MIB, 48}, {"128 KiB at a time", 128 << 10, 160}, {"64 KiB here and there", 64 << 10, 200}, {"4 KiB here and there", 4096, 300},
    };
    uint32_t at = 1;
    for (size_t w = 0; w < sizeof way / sizeof *way; ++w) {
        bool row = w < 2;
        off_t from = end / 4 + (off_t)w * 64 * MIB;      /* not the same place twice: it has a cache */
        double start = now();
        size_t done = 0;
        for (int i = 0; i < way[w].times; ++i) {
            at = at * 1103515245u + 12345u;
            off_t place = row ? from + (off_t)i * (off_t)way[w].bytes : (off_t)(at >> 2) * 4096 % (end - (off_t)MIB);
            ssize_t n = pread(fd, buffer, way[w].bytes, place);
            if (n <= 0) break;
            done += (size_t)n;
        }
        double took = now() - start;
        printf("storage itself, %-22s %.1f MiB/s, %.2f ms each\n", way[w].name, (double)done / MIB * 1e3 / took, took / way[w].times);
    }
out:
    free(buffer);
    if (fd >= 0) close(fd);
}

static void storage(const char *path)
{
    glob_t found = {0};
    if (!path && !glob("/usr/lib/libWPEWebKit-*.so.?*", 0, NULL, &found)) path = found.gl_pathv[0];
    int fd = path ? open(path, O_RDONLY | O_CLOEXEC) : -1;
    struct stat s;
    if (fd < 0 || fstat(fd, &s) || s.st_size < (off_t)MIB) {
        printf("%-24s no large file to read\n", "files");
        goto out;
    }
    static unsigned char buffer[128 * 1024];
    size_t size = (size_t)s.st_size < 48u * MIB ? (size_t)s.st_size : 48u * MIB, done = 0;
    posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
    double start = now();
    for (ssize_t n; done < size && (n = read(fd, buffer, sizeof buffer)) > 0;) done += (size_t)n;
    printf("%-24s %.1f MiB/s\n", "files, in a row", (double)done / MIB * 1e3 / (now() - start));
    posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
    posix_fadvise(fd, 0, 0, POSIX_FADV_RANDOM);
    uint32_t pages = (uint32_t)(size / 4096), at = 1;
    start = now();
    for (int i = 0; i < 200; ++i) {
        at = (at * 40503u + 7919u) % pages;
        if (pread(fd, buffer, 4096, (off_t)at * 4096) != 4096) break;
    }
    printf("%-24s %.1f ms\n", "files, one random read", (now() - start) / 200);
out:
    if (fd >= 0) close(fd);
    globfree(&found);
}

/* ---- screen ---- */

static struct { int fd; uint32_t fb, width, height, pitch; size_t size; uint16_t *pixels; } screen = {.fd = -1};

static bool screen_open(void)
{
    uint32_t connectors[8] = {0}, crtcs[8] = {0};
    for (int card = 0; card < 4; ++card) {
        char path[32];
        snprintf(path, sizeof path, "/dev/dri/card%d", card);
        int fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        struct drm_mode_card_res res = {.connector_id_ptr = (uintptr_t)connectors, .count_connectors = 8,
                                        .crtc_id_ptr = (uintptr_t)crtcs, .count_crtcs = 8};
        /* The graphics chip has a card of its own, without any screen. */
        if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) || !res.count_connectors || !res.count_crtcs) {
            close(fd);
            continue;
        }
        struct drm_mode_modeinfo modes[32];
        struct drm_mode_get_connector c = {.connector_id = connectors[0], .modes_ptr = (uintptr_t)modes, .count_modes = 32};
        struct drm_mode_create_dumb dumb = {.bpp = 16};
        struct drm_mode_fb_cmd fb = {.bpp = 16, .depth = 16};
        struct drm_mode_map_dumb map = {0};
        struct drm_mode_crtc crtc = {.crtc_id = crtcs[0], .set_connectors_ptr = (uintptr_t)connectors,
                                     .count_connectors = 1, .mode_valid = 1};
        const char *what = "connector";
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) || !c.count_modes) goto bad;
        crtc.mode = modes[0];
        dumb.width = fb.width = modes[0].hdisplay;
        dumb.height = fb.height = modes[0].vdisplay;
        what = "picture";
        if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &dumb)) goto bad;
        fb.pitch = dumb.pitch;
        fb.handle = map.handle = dumb.handle;
        if (ioctl(fd, DRM_IOCTL_MODE_ADDFB, &fb) || ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &map)) goto bad;
        void *pixels = mmap(NULL, dumb.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)map.offset);
        if (pixels == MAP_FAILED) goto bad;
        memset(pixels, 0, dumb.size);
        what = "showing it";
        crtc.fb_id = fb.fb_id;
        if (ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &crtc)) goto bad;
        screen.fd = fd;
        screen.fb = fb.fb_id;
        screen.width = fb.width;
        screen.height = fb.height;
        screen.pitch = fb.pitch / 2;
        screen.size = dumb.size;
        screen.pixels = pixels;
        return true;
bad:
        printf("%s: %s: %s\n", path, what, strerror(errno));
        close(fd);
        return false;
    }
    printf("no screen\n");
    return false;
}

static void box(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint16_t colour)
{
    for (uint32_t j = y; j < y + h && j < screen.height; ++j)
        for (uint32_t i = x; i < x + w && i < screen.width; ++i) screen.pixels[j * screen.pitch + i] = colour;
}

/* A number as on a pocket calculator. */
static void number(uint32_t x, uint32_t y, unsigned n, uint16_t colour)
{
    static const uint8_t lit[10] = {0x77, 0x24, 0x5d, 0x6d, 0x2e, 0x6b, 0x7b, 0x25, 0x7f, 0x6f};
    static const uint8_t bar[7][4] = {{4, 0, 16, 4}, {0, 4, 4, 16}, {20, 4, 4, 16}, {4, 20, 16, 4},
                                      {0, 24, 4, 16}, {20, 24, 4, 16}, {4, 40, 16, 4}};
    for (unsigned digit = 0; digit < 2; ++digit, n /= 10)
        for (unsigned s = 0; s < 7; ++s)
            if (lit[n % 10] >> s & 1)
                box(x + (1 - digit) * 32 + bar[s][0], y + bar[s][1], bar[s][2], bar[s][3], colour);
}

/* What shows a disturbed bus: fine checks, smooth shades and plain grey. And an
 * upright bar that moves, which looks cut or slanted when a picture goes out
 * while the panel reads it. */
static void picture(unsigned speed, unsigned light, unsigned frame)
{
    uint32_t w = screen.width, h = screen.height;
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            uint32_t shade = x * 255 / (w - 1);
            uint16_t c = 0x8410;
            if (y >= h / 4 && y < h / 2) c = (x ^ y) & 1 ? 0xffff : 0;
            else if (y >= h / 2 && y < h * 5 / 8) c = (uint16_t)(shade >> 3 << 11);
            else if (y >= h * 5 / 8 && y < h * 3 / 4) c = (uint16_t)(shade >> 2 << 5);
            else if (y >= h * 3 / 4 && y < h * 7 / 8) c = (uint16_t)(shade >> 3);
            else if (y >= h * 7 / 8) c = (uint16_t)(shade >> 3 << 11 | shade >> 2 << 5 | shade >> 3);
            screen.pixels[y * screen.pitch + x] = c;
        }
    number(16, 16, speed, 0xffff);
    number(w - 72, 16, light, 0xffe0);
    box(frame * 8 % w, 0, 12, h, 0xf800);
}

/* Time the processors spent working since the last call, of one core. */
static double busy(void)
{
    static double before;
    double v[8] = {0}, all = 0;
    FILE *f = fopen("/proc/stat", "re");
    if (f) {
        if (fscanf(f, "cpu %lf %lf %lf %lf %lf %lf %lf %lf", v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6, v + 7) == 8)
            all = v[0] + v[1] + v[2] + v[5] + v[6] + v[7];
        fclose(f);
    }
    double spent = all - before;
    before = all;
    return spent * 1e3 / (double)sysconf(_SC_CLK_TCK);
}

static int screen_test(double each)
{
    /* The first one is the driver's own. At 40 MHz the lowest rows break. */
    static const struct { unsigned mhz; bool pairs; } ways[] = {{50, 1}, {50, 0}, {40, 1}, {40, 0}};
    static const unsigned lights[] = {10, 14};
    glob_t light = {0};
    if (glob("/sys/class/backlight/*/brightness", 0, NULL, &light)) printf("no backlight to set\n");
    else {
        /* Else the shell, which doesn't know about the test, leaves it lit and black. */
        char path[256], power[16];
        snprintf(path, sizeof path, "%.*s/bl_power", (int)(strrchr(light.gl_pathv[0], '/') - light.gl_pathv[0]), light.gl_pathv[0]);
        if (text(path, power, sizeof power) && *power != '0') {
            printf("the screen is off: press a key on the phone first\n");
            return 1;
        }
    }
    if (!screen_open()) return 1;
    for (unsigned l = 0; l < 2; ++l)
        for (unsigned s = 0; s < sizeof ways / sizeof *ways && !stop; ++s) {
            long hz = ways[s].mhz * 1000000L;
            if (light.gl_pathc) borrow(light.gl_pathv[0], lights[l]);
            bool set = borrow(SCREEN_HZ, hz) && borrow(SCREEN_HZ "_bright", hz) && borrow(SCREEN_SYNC, 1) && borrow(SCREEN_PAIRS, ways[s].pairs);
            double end = now() + each, sent = 0;
            unsigned frames = 0;
            busy();
            double start = now();
            while (now() < end && !stop) {
                picture(ways[s].mhz, lights[l], frames++);
                struct drm_mode_fb_dirty_cmd dirty = {.fb_id = screen.fb};
                double t = now();
                if (ioctl(screen.fd, DRM_IOCTL_MODE_DIRTYFB, &dirty)) {
                    printf("sending a picture: %s\n", strerror(errno));
                    stop = 1;
                }
                sent += now() - t;
            }
            double all = now() - start;
            char bus[16];
            double cpu = busy() * 100 / all;
            printf("light %-2u %u MHz%s%s: %.1f ms a picture, %.1f a second, one core %.0f%% busy", lights[l], ways[s].mhz,
                   ways[s].pairs ? ", two pixels at once" : "", set ? "" : " (NOT SET)",
                   sent / frames, frames * 1e3 / all, cpu);
            if (text(SCREEN_US, bus, sizeof bus)) printf(", %.1f ms of it on the bus", atoi(bus) / 1e3);
            printf("\n");
            fflush(stdout);
        }
    give_back();
    globfree(&light);
    munmap(screen.pixels, screen.size);
    close(screen.fd);   /* the kernel shows its own console or the shell again */
    return 0;
}

/* ---- camera ---- */

static int camera_open(void)
{
    glob_t nodes = {0};
    int fd = -1;
    if (glob(VIDEO_CLASS "video*", 0, NULL, &nodes)) return -1;
    for (size_t i = 0; fd < 0 && i < nodes.gl_pathc; ++i) {
        char path[300], name[64];
        snprintf(path, sizeof path, "%s/name", nodes.gl_pathv[i]);
        if (!text(path, name, sizeof name) || strcmp(name, "msm8905-cam")) continue;
        snprintf(path, sizeof path, "/dev/%s", strrchr(nodes.gl_pathv[i], '/') + 1);
        fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0) printf("%s: %s\n", path, strerror(errno));
    }
    globfree(&nodes);
    return fd;
}

/* One way to use it, for a while. Shows how bright the pictures are, never what
 * is on them. */
static bool camera_run(const char *what, unsigned format, bool grey, double each)
{
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    struct v4l2_format f = {.type = type};
    struct v4l2_streamparm parm = {.type = type};
    struct v4l2_requestbuffers want = {.count = 1, .type = type, .memory = V4L2_MEMORY_MMAP};
    struct v4l2_buffer b = {.type = type, .memory = V4L2_MEMORY_MMAP};
    int fd = camera_open();
    bool good = false;
    uint8_t *map = MAP_FAILED;
    if (fd < 0) {
        printf("no camera\n");
        return false;
    }
    f.fmt.pix.pixelformat = format;
    parm.parm.capture.capturemode = grey ? V4L2_MODE_HIGHQUALITY : 0;
    if (ioctl(fd, VIDIOC_S_FMT, &f) || f.fmt.pix.pixelformat != format) {
        printf("%-34s not in this driver\n", what);
        close(fd);
        return true;
    }
    double began = now(), first = 0, last = 0, longest = 0;
    unsigned pictures = 0;
    uint64_t sum = 0, count = 1;
    if (ioctl(fd, VIDIOC_S_PARM, &parm) || ioctl(fd, VIDIOC_REQBUFS, &want) || ioctl(fd, VIDIOC_QUERYBUF, &b)) goto out;
    map = mmap(NULL, b.length, PROT_READ, MAP_SHARED, fd, b.m.offset);
    if (map == MAP_FAILED || ioctl(fd, VIDIOC_QBUF, &b) || ioctl(fd, VIDIOC_STREAMON, &type)) goto out;
    while (!stop && (!first || last - first < each)) {
        if (ioctl(fd, VIDIOC_DQBUF, &b) || ioctl(fd, VIDIOC_QBUF, &b)) goto out;
        double t = now();
        if (!first) {
            first = t;
            busy();
        } else {
            ++pictures;
            if (t - last > longest) longest = t - last;
        }
        last = t;
    }
    int load = (int)(busy() * 100 / (last - first));
    sum = count = 0;
    for (size_t i = 0; i < b.bytesused; i += 97, ++count)
        sum += format == V4L2_PIX_FMT_RGB24 || i >= 240 * 320 * 2 ? map[i] : (((uint16_t *)(void *)map)[i / 2] >> 5 & 63) * 4;
    printf("%-34s %.1f a second, longest wait %.0f ms, first after %.0f ms, brightness %u, its program %d%% of a core\n",
           what, pictures * 1e3 / (last - first), longest, first - began, (unsigned)(sum / count), load);
    good = true;
out:
    if (!good) printf("%-34s failed after %u pictures: %s\n", what, pictures, strerror(errno));
    ioctl(fd, VIDIOC_STREAMOFF, &type);
    if (map != MAP_FAILED) munmap(map, b.length);
    close(fd);
    return good;
}

static int camera_test(double each)
{
    bool good = camera_run("view", V4L2_PIX_FMT_RGB565, false, each) &&
                camera_run("view and grey for codes", V4L2_PIX_FMT_RGB565, true, each) &&
                camera_run("800 x 600", V4L2_PIX_FMT_RGB24, false, each);
    if (good && borrow(CAMERA_SINGLE, 1))
        good = camera_run("800 x 600, stopping in between", V4L2_PIX_FMT_RGB24, false, each);
    give_back();
    return !good;
}

int main(int argc, char **argv)
{
    struct sigaction act = {.sa_handler = halt};
    sigaction(SIGINT, &act, NULL);
    sigaction(SIGTERM, &act, NULL);
    sigaction(SIGHUP, &act, NULL);
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc > 1 && !strcmp(argv[1], "screen")) return screen_test(argc > 2 ? atof(argv[2]) * 1e3 : 5000);
    if (argc > 1 && !strcmp(argv[1], "camera")) return camera_test(argc > 2 ? atof(argv[2]) * 1e3 : 5000);
    processor();
    if (!stop) memory();
    if (!stop) compressed();
    if (!stop) storage(argc > 1 ? argv[1] : NULL);
    if (!stop) chip();
    return 0;
}
