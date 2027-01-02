/* /init of the decoder's RAM test. Starts the Venus video decoder step by step,
 * compares its pictures with a software decoder's and reports over USB. Then it
 * switches the phone off. See docs/video-decoder.md.
 *
 * It reads one file from the phone's storage, mounted read-only, and writes
 * nothing there. In QEMU Linux's own test decoder stands in for Venus. */
#define _GNU_SOURCE
#include "../boot/slot-root.h"
#include "../media/chip.h"
#include "../power.h"
#include "../web/film-scale.h"
#include "v4l2-decode.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/fb.h>
#include <linux/fs.h>
#include <linux/watchdog.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define TAG "OPENFLIP_DECODER "
#define LOUD "/sys/module/venus_core/parameters/loud"   /* only with --trace */
#define RELEASE "6.18.71-openflip"
enum { SYSTEM_SECTORS = 1638400, FIRMWARE_LIMIT = 4 << 20 };
enum { STUCK_S = 20, TOTAL_S = 170, LISTEN_S = 120 };

static const struct board {
    const char *compatible, *nodes[2], *decoder;
} boards[] = {
    {
        "nokia,beatles",
        {"/soc@0/iommu@1e20000", "/soc@0/video-codec@1d00000"},
        "qcom-venus-decoder",
    }, {
        "linux,dummy-virt",
        {"/openflip-first", "/openflip-second"},
        "stateful-decoder",
    },
};
static const struct board *board;
enum { DEVICE = 300 };    /* a path in /sys */
static char device[DEVICE];    /* the decoder */

static long seconds(void)
{
    struct timespec now = {0};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec;
}

static ssize_t slurp(const char *path, char *out, size_t size)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = read(fd, out, size - 1);
    close(fd);
    if (n >= 0) out[n] = 0;
    return n;
}

static bool put(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return false;
    ssize_t n = write(fd, text, strlen(text));
    int error = n < 0 ? errno : EIO;
    close(fd);
    errno = error;
    return n == (ssize_t)strlen(text);
}

/* ---- the work, in a process of its own ---- */

static int out = -1, answer = -1;

/* Waits until the line has left the phone, because the next step may hang it. */
__attribute__((format(printf, 1, 2))) static void say(const char *format, ...)
{
    char line[512];
    va_list list;
    va_start(list, format);
    int n = vsnprintf(line, sizeof line - 1, format, list);
    va_end(list);
    if (n > (int)sizeof line - 2) n = sizeof line - 2;
    line[n++] = '\n';
    if (write(out, line, n) != n || read(answer, line, 1) != 1) _exit(3);
}

static void alive(void)
{
    static long last;
    if (seconds() == last) return;
    last = seconds();
    if (write(out, "\n", 1) != 1) _exit(3);
}

static _Noreturn void stop(const char *step, const char *why)
{
    say("fail %s %s", step, why);
    _exit(1);
}

/* The maker's signed file. Only the phone has it. */
static void copy_firmware(void)
{
    char number[16];
    int rc;
    for (int i = 0; (rc = slot_partition("system", SYSTEM_START, SYSTEM_SECTORS, number)) && i < 50; ++i)
        usleep(100000);
    if (rc) stop("file", "no system partition of this phone");
    unsigned major_number, minor_number;
    if (sscanf(number, "%u:%u", &major_number, &minor_number) != 2 ||
        mknod("/system-device", S_IFBLK | 0400, makedev(major_number, minor_number))) stop("file", "device");
    int disk = open("/system-device", O_RDONLY | O_CLOEXEC), on = 1;
    if (disk < 0 || ioctl(disk, BLKROSET, &on)) stop("file", "write protection");
    mkdir("/system", 0700);
    /* noload: nothing from the journal is written back */
    if (mount("/system-device", "/system", "ext4", MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC, "noload"))
        stop("file", "the system partition holds no KaiOS");
    int in = open("/system/etc/firmware/venus.mbn", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    struct stat st;
    if (in < 0 || fstat(in, &st) || !S_ISREG(st.st_mode)) stop("file", "no venus.mbn");
    if (st.st_size < 4096 || st.st_size > FIRMWARE_LIMIT) stop("file", "size");
    char *data = malloc(st.st_size);
    mkdir("/lib", 0755);
    mkdir("/lib/firmware", 0755);
    int copy = open("/lib/firmware/venus.mbn", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (!data || copy < 0 || read(in, data, st.st_size) != st.st_size ||
        write(copy, data, st.st_size) != st.st_size) stop("file", "copy");
    if (memcmp(data, "\177ELF", 4)) stop("file", "not a firmware");
    free(data);
    close(copy);
    close(in);
    umount("/system");
    ioctl(disk, BLKROSET, &(int){0});
    close(disk);
    say("ok file %lld bytes", (long long)st.st_size);
}

static void load(const char *name, const char *options)
{
    char path[64];
    snprintf(path, sizeof path, "/modules/%s.ko", name);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) stop("module", name);
    say("step module %s", name);
    if (syscall(SYS_finit_module, fd, options, 0)) stop("module", strerror(errno));
    close(fd);
}

/* One line for each: its name, a space and its options. */
static void load_all(void)
{
    char text[1024], *save;
    if (slurp("/modules/order", text, sizeof text) <= 0) stop("module", "no list");
    for (char *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *options = strchr(line, ' ');
        if (options) *options++ = 0;
        load(line, options ? options : "");
    }
}

/* Linux names a device after its address only if the node has a `reg`, which the
 * IOMMU's hasn't. So look for the node itself. */
static bool device_of(const char *node, char path[DEVICE])
{
    char from[DEVICE], to[PATH_MAX];
    struct dirent *item;
    bool found = false;
    DIR *dir = opendir("/sys/bus/platform/devices");
    while (dir && !found && (item = readdir(dir))) {
        snprintf(from, sizeof from, "/sys/bus/platform/devices/%s/of_node", item->d_name);
        ssize_t n = readlink(from, to, sizeof to - 1);
        if (n < 0) continue;
        to[n] = 0;
        const char *base = strstr(to, "/devicetree/base/");
        if ((found = base && !strcmp(base + 16, node)))
            snprintf(path, DEVICE, "/sys/bus/platform/devices/%s", item->d_name);
    }
    if (dir) closedir(dir);
    return found;
}

static bool has_driver(const char *device)
{
    char path[DEVICE + 8];
    snprintf(path, sizeof path, "%s/driver", device);
    return !access(path, F_OK);
}

/* A device that waits for another one says nothing in the log. */
static const char *why_not(const char *device)
{
    char path[DEVICE + 24], text[4];
    if (!*device) return "no device for its node";
    snprintf(path, sizeof path, "%s/waiting_for_supplier", device);
    bool waits = slurp(path, text, sizeof text) > 0 && *text == '1';
    return waits ? "waits for another device" : has_driver(device) ? "no video device" : "its driver gave up";
}

static int start_decoder(void)
{
    char node[32], iommu[DEVICE] = "", text[128];
    /* Both are on from the start with decoder-image.py --on. */
    if (!put("/sys/module/node_on/parameters/path", board->nodes[0]) && errno != EEXIST) stop("iommu", strerror(errno));
    for (int i = 0; !device_of(board->nodes[0], iommu) || !has_driver(iommu); ++i, usleep(100000)) {
        if (i >= 50) stop("iommu", why_not(iommu));
        alive();
    }
    say("ok iommu %s", strrchr(iommu, '/') + 1);
    load_all();
    say("step decoder");
    if (!put("/sys/module/node_on/parameters/path", board->nodes[1]) && errno != EEXIST) stop("decoder", strerror(errno));
    int fd = -1;
    for (int i = 0; fd < 0 && i < 100; ++i, usleep(100000)) {
        alive();
        fd = decoder_open(board->decoder, node);
    }
    device_of(board->nodes[1], device);
    if (fd < 0) stop("decoder", why_not(device));
    say("ok decoder %s", node);
    decoder_formats(fd, true, text, sizeof text);
    say("codecs %s", text);
    decoder_formats(fd, false, text, sizeof text);
    say("pictures %s", text);
    return fd;
}

struct load { unsigned long long busy, all; };
static struct load load_now(void)
{
    char text[256];
    unsigned long long v[8] = {0};
    struct load now = {0};
    if (slurp("/proc/stat", text, sizeof text) <= 0) return now;
    sscanf(text, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", v, v+1, v+2, v+3, v+4, v+5, v+6, v+7);
    for (int i = 0; i < 8; ++i) now.all += v[i];
    now.busy = now.all - v[3] - v[4];
    return now;
}

static unsigned failures;

static const struct clip_head *clip_open(const char *name, size_t *size)
{
    char path[64];
    struct stat st;
    snprintf(path, sizeof path, "/clips/%s", name);
    int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file < 0 || fstat(file, &st)) stop("clip", name);
    const struct clip_head *clip = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE | MAP_POPULATE, file, 0);
    close(file);
    if (clip == MAP_FAILED) stop("clip", name);
    *size = st.st_size;
    return clip;
}

static void run_clip(int fd, const char *name, const char *mode, const struct decode_options *options)
{
    size_t size;
    const struct clip_head *clip = clip_open(name, &size);
    if (!decoder_has(fd, clip->codec)) say("skip %s %s: not among its codecs", name, mode);
    else {
        say("step %s %s", name, mode);
        struct load before = load_now();
        struct decode_result r = decode_clip(fd, clip, size, options);
        struct load after = load_now();
        unsigned busy = after.all > before.all ? 200 * (after.busy - before.busy) / (after.all - before.all) : 0;
        bool whole = !r.failed[0] && !r.wrong && r.pictures >= clip->units;
        if (!whole) ++failures;
        /* processor: 200 means both cores */
        say("%s %s %s pictures=%u/%u wrong=%u first=%u ms=%u fps=%u start_ms=%u processor=%u%% "
            "buffers=%u %ux%u stride=%u changes=%u other_size=%u%s%s",
            whole ? "ok" : "bad", name, mode, r.pictures, clip->units, r.wrong, r.first_wrong, r.total_ms,
            r.total_ms ? r.pictures * 1000 / r.total_ms : 0, r.first_ms, busy, r.buffers, r.coded_width,
            r.coded_height, r.stride, r.changes, r.other_size, r.failed[0] ? " error=" : "", r.failed);
    }
    munmap((void *)clip, size);
}

static int64_t now_us(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * 1000000LL + now.tv_nsec / 1000;
}

/* The same with the part that Files has of it, native/media/chip.c. It jumps back to the
 * beginning so many times, each time a little earlier, and then it goes to the end. */
static void run_files(const char *name, unsigned jumps)
{
    enum { UNITS = 1000, QUIET = 60 };
    size_t size;
    const struct clip_head *clip = clip_open(name, &size);
    const struct clip_unit *unit = (const void *)(clip + 1);
    const uint8_t *from = (const void *)(unit + clip->units), *data = from;
    const enum chip_codec codec = !memcmp(&clip->codec, "H264", 4) ? CHIP_H264 : !memcmp(&clip->codec, "VP80", 4) ? CHIP_VP8 : CHIP_FWHT;
    unsigned fed = 0, shown = 0, wrong = 0, twice = 0, jumped = 0, all = 0, quiet = 0;
    static bool came[UNITS];
    bool over = false, good = clip->units < UNITS && chip_start(codec, clip->width, clip->height);
    int64_t start = now_us();
    memset(came, 0, sizeof came);
    say("step %s files", name);
    while (good && !over && quiet < QUIET) {
        struct chip_picture p;
        enum chip_said said = chip_take(&p);
        alive();
        if (said == CHIP_PICTURE) {
            const struct clip_unit *want = unit + (shown < clip->units ? shown : 0);
            uint32_t crc = 0;
            for (int y = 0; y < p.h; ++y) crc = crc32_update(crc, p.luma + y * p.stride, p.w);
            for (int y = 0; y < p.h / 2; ++y) crc = crc32_update(crc, p.chroma + y * p.stride, p.w);
            wrong += crc != want->crc || p.w != want->width || p.h != want->height || p.lasts != 7;
            twice += p.when < 0 || p.when >= clip->units || came[p.when];
            if (p.when >= 0 && p.when < UNITS) came[p.when] = true;
            ++shown, ++all;
            quiet = 0;
            if (jumped < jumps && shown + jumped >= 20) {
                ++jumped;
                good = chip_jump();
                fed = shown = 0;
                data = from;
                memset(came, 0, sizeof came);
            }
        } else if (said == CHIP_OVER) over = true;
        else if (said == CHIP_FAILED) good = false;
        else if (fed < clip->units && chip_room()) {
            good = chip_give(data, unit[fed].bytes, fed, 7);
            data += unit[fed++].bytes;
            if (good && fed == clip->units) good = chip_end();
        } else chip_wait(50), ++quiet;
    }
    chip_stop();
    bool whole = good && over && !wrong && !twice && shown == clip->units;
    if (!whole) ++failures;
    say("%s %s files pictures=%u/%u wrong=%u twice=%u jumps=%u ms=%lld other_size=0%s%s", whole ? "ok" : "bad", name, all, clip->units, wrong, twice, jumped,
        (long long)(now_us() - start) / 1000, good ? "" : " error=", good ? quiet >= QUIET ? " no picture" : "" : strerror(errno));
    munmap((void *)clip, size);
}

/* ---- the clip on the screen, at its own speed ---- */

struct screen {
    int fd;
    unsigned width, height, bytes, line, late, shown;
    int64_t start;
    unsigned fps;
    uint8_t row[240 * 4];
};

static unsigned limit(int value)
{
    return value < 0 ? 0 : value > 255 ? 255 : value;
}

static void draw(void *context, const struct picture *p)
{
    struct screen *s = context;
    if (!s->start) s->start = now_us();
    int64_t due = s->start + p->number * 1000000LL / s->fps, now = now_us();
    if (now > due + 1000000 / s->fps) {
        ++s->late;
        return;
    }
    if (now < due) usleep(due - now);
    unsigned height = s->width * p->height / p->width, top = (s->height - height) / 2;
    /* BT.601, limited range */
    for (unsigned y = 0; y < height; ++y) {
        unsigned from = y * p->height / height;
        const uint8_t *luma = p->luma + from * p->stride, *chroma = p->chroma + from / 2 * p->stride;
        for (unsigned x = 0; x < s->width; ++x) {
            unsigned at = x * p->width / s->width;
            int c = 298 * (luma[at] - 16) + 128, u = chroma[at & ~1U] - 128, v = chroma[at | 1] - 128;
            unsigned r = limit((c + 409 * v) >> 8), g = limit((c - 100 * u - 208 * v) >> 8), b = limit((c + 516 * u) >> 8);
            if (s->bytes == 2) {
                uint16_t pixel = (r >> 3) << 11 | (g >> 2) << 5 | b >> 3;
                memcpy(s->row + x * 2, &pixel, 2);
            } else {
                uint32_t pixel = r << 16 | g << 8 | b;
                memcpy(s->row + x * 4, &pixel, 4);
            }
        }
        if (pwrite(s->fd, s->row, s->width * s->bytes, (off_t)(top + y) * s->line) < 0) return;
    }
    ++s->shown;
}

static void play(int fd, const char *name)
{
    struct screen s = {.fd = open("/dev/fb0", O_RDWR | O_CLOEXEC), .fps = 30};
    struct fb_var_screeninfo v;
    struct fb_fix_screeninfo f;
    if (s.fd < 0 || ioctl(s.fd, FBIOGET_VSCREENINFO, &v) || ioctl(s.fd, FBIOGET_FSCREENINFO, &f) ||
        v.xres != 240 || v.yres != 320 || (v.bits_per_pixel != 16 && v.bits_per_pixel != 32)) {
        say("skip screen");
        if (s.fd >= 0) close(s.fd);
        return;
    }
    s.width = v.xres;
    s.height = v.yres;
    s.bytes = v.bits_per_pixel / 8;
    s.line = f.line_length;
    ioctl(s.fd, FBIOBLANK, FB_BLANK_UNBLANK);
    run_clip(fd, name, "screen", &(struct decode_options){.show = draw, .context = &s, .alive = alive});
    say("screen shown=%u late=%u", s.shown, s.late);
    close(s.fd);
}

/* What the browser does with each picture: native/web/film-scale.c takes it from the
 * decoder's memory, which isn't cached, to the screen's size. And the same from a
 * copy, to see what that memory costs. */
struct scaling { struct film_scaler *how; uint8_t *copy; long long there, copied, alike; unsigned pictures; };

static long long microseconds(void)
{
    struct timespec now = {0};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * 1000000LL + now.tv_nsec / 1000;
}

static void scale(void *context, const struct picture *p)
{
    enum { WIDTH = 320, HEIGHT = 180 };
    static uint16_t out[WIDTH * HEIGHT];
    struct scaling *s = context;
    const int stride[3] = {(int)p->stride, (int)p->stride, 0};
    const unsigned luma = p->stride * p->height, chroma = p->stride * ((p->height + 1) / 2);
    if (!s->how) {
        s->how = film_scaler_new(&(struct film_scale){(int)p->width, (int)p->height, 0, 0, p->width, p->height, WIDTH, HEIGHT, true, false, false});
        s->copy = malloc(luma + chroma);
        if (!s->how || !s->copy) return;
    }
    long long start = microseconds();
    film_scaler_run(s->how, (const uint8_t *const[3]){p->luma, p->chroma, NULL}, stride, out);
    long long scaled = microseconds();
    memcpy(s->copy, p->luma, luma);
    memcpy(s->copy + luma, p->chroma, chroma);
    long long copied = microseconds();
    film_scaler_run(s->how, (const uint8_t *const[3]){s->copy, s->copy + luma, NULL}, stride, out);
    s->alike += microseconds() - copied;
    s->copied += copied - scaled;
    s->there += scaled - start;
    ++s->pictures;
}

/* After the firmware has crashed, the driver starts it again. Until then it takes no film. */
static void recover(int *fd)
{
    long long start = microseconds();
    char node[32];
    for (int i = 0; i < 30; ++i, usleep(500000)) {
        alive();
        const unsigned before = failures;
        close(*fd);
        if ((*fd = decoder_open(board->decoder, node)) < 0) continue;
        run_clip(*fd, "240p", "recovery", &(struct decode_options){.verify = true, .alive = alive});
        if (failures == before) {
            say("ok recovery after %lld ms", (microseconds() - start) / 1000);
            return;
        }
        failures = before;
    }
    say("bad recovery");
    ++failures;
}

static _Noreturn void work(void)
{
    char text[32], path[DEVICE + 24];
    struct power_snapshot power = power_read();
    /* The first reading can be a little high. */
    for (int i = 0; i < 20 && (power.voltage_uv < BATTERY_MIN_UV || power_above_design(&power)); ++i, usleep(250000))
        power = power_read();
    if (power.voltage_uv == POWER_UNKNOWN) say("battery unknown");
    else {
        say("battery %d mV", power.voltage_uv / 1000);
        if (power.voltage_uv < BATTERY_MIN_UV || power_above_design(&power)) stop("battery", "outside its range");
    }
    copy_firmware();
    load("node_on", "");
    say("step iommu");
    int fd = start_decoder();
    const struct decode_options check = {.verify = true, .alive = alive}, fast = {.alive = alive},
                                jump = {.verify = true, .restart_at = 20, .alive = alive},
                                jumps = {.verify = true, .restart_at = 20, .restarts = 12, .alive = alive},
                                first = {.verify = true, .restart_at = 20, .restarts = 12, .pictures_first = true, .alive = alive};
    run_clip(fd, "240p", "check", &check);
    put(LOUD, "N");
    if (failures) {             /* the rest wouldn't say more, but this tells them apart */
        const struct decode_options more = {.verify = true, .buffers = 24, .alive = alive};
        run_clip(fd, "240p", "buffers", &more);
        run_clip(fd, "360p", "check", &check);
        run_clip(fd, "vp8", "check", &check);
        stop("240p", "the first clip is wrong");
    }
    run_clip(fd, "240p", "fast", &fast);

    /* Most failures of such a core are in the sleep between two films. */
    close(fd);
    snprintf(path, sizeof path, "%s/power/runtime_status", device);
    text[0] = 0;
    for (int i = 0; i < 60 && strncmp(text, "suspended", 9) && strncmp(text, "unsupported", 11); ++i, usleep(100000)) {
        alive();
        slurp(path, text, sizeof text);
    }
    text[strcspn(text, "\n")] = 0;
    say("%s sleep %s", strcmp(text, "active") ? "ok" : "bad", text);
    if ((fd = decoder_open(board->decoder, path)) < 0) stop("sleep", strerror(errno));
    run_clip(fd, "240p", "again", &check);

    play(fd, "240p-long");
    struct scaling s = {0};
    run_clip(fd, "240p", "scale", &(struct decode_options){.show = scale, .context = &s, .alive = alive});
    if (s.pictures) say("scale us=%lld copy=%lld from_copy=%lld", s.there / s.pictures, s.copied / s.pictures, s.alike / s.pictures);
    run_clip(fd, "360p", "check", &check);
    run_clip(fd, "360p", "fast", &fast);
    run_clip(fd, "720p", "check", &check);
    run_clip(fd, "720p", "fast", &fast);
    run_clip(fd, "vp8", "check", &check);
    unsigned before = failures;
    run_clip(fd, "change", "check", &check);
    if (failures != before) recover(&fd);
    unsigned changed = failures;
    put(LOUD, "Y");
    run_clip(fd, "240p", "jump", &jump);
    put(LOUD, "N");
    if (failures != changed) recover(&fd);
    changed = failures;
    run_clip(fd, "240p", "jumps", &jumps);
    if (failures != changed) recover(&fd);
    /* VP8 has a decoder of its own in there. */
    run_clip(fd, "vp8", "jumps", &jumps);
    /* GStreamer's order. vicodec announces its size again then, and starts over. */
    if (board == boards) run_clip(fd, "240p", "jumps-gst", &first);
    if (chip_open(board->decoder) < 0) say("bad files"), ++failures;
    else {
        run_files("240p", 0);
        run_files("240p", 12);
        run_files("720p", 0);
        run_files("change", 0);
        if (board == boards) run_files("vp8", 12);
    }
    /* With --trace the driver has a switch for what crashed the firmware until patch 0327. */
    if (failures == before && put("/sys/module/venus_dec/parameters/go_on", "Y")) {
        run_clip(fd, "change", "crash", &check);
        put("/sys/module/venus_dec/parameters/go_on", "N");
        if (failures == before) say("skip recovery: no crash");
        else {
            failures = before;
            recover(&fd);
        }
    }
    close(fd);
    say("%s", failures ? "fail some clips" : "pass");
    _exit(failures ? 1 : 0);
}

/* ---- PID 1: the log, the watchdog and the end ---- */

static int port = -1;
static char record[200000];
static size_t recorded;

/* The gadget's queue only empties while a program on the computer reads. */
static bool sent(int tenths)
{
    for (int i = 0; i < tenths * 10; ++i) {
        int queued = 0;
        if (ioctl(port, TIOCOUTQ, &queued) || !queued) return true;
        usleep(10000);
    }
    return false;
}

static void transmit(const char *line)
{
    for (int i = 0; *line && i < 50; ++i) {
        ssize_t n = write(port, line, strlen(line));
        if (n > 0) line += n;
        else if (errno == EAGAIN) usleep(20000);
        else return;
    }
}

static void line_out(const char *kind, const char *text)
{
    char line[640];
    int n = snprintf(line, sizeof line, TAG "%ld %s%s\r\n", seconds(), kind, text);
    if (n >= (int)sizeof line) n = sizeof line - 1;
    if (recorded + n < sizeof record) {
        memcpy(record + recorded, line, n + 1);
        recorded += n;
    }
    transmit(line);
}

/* What the kernel says. Before the test only what belongs to it, and then all.
 * Nothing of that names this phone. The computer drops lines that it has already,
 * so each gets a number. */
static void kernel_lines(int kmsg, bool all)
{
    char text[1024];
    ssize_t n;
    static unsigned count;
    while ((n = read(kmsg, text, sizeof text - 1)) > 0 || (n < 0 && errno == EPIPE)) {
        if (n < 0) continue;
        text[n] = 0;
        char *message = strchr(text, ';');
        /* ext4 names the file system, which is different on every phone */
        if (!message || strstr(message, "EXT4-fs") ||
            (!all && !strstr(message, "venus") && !strstr(message, "iommu")) || ++count > 9000) continue;
        message[1 + strcspn(message + 1, "\n")] = 0;
        char kind[24];
        snprintf(kind, sizeof kind, "kernel %u ", count);
        line_out(kind, message + 1);
    }
}

/* If the kernel crashed the last time, it left its last words in memory. */
static void last_crash(void)
{
    static char text[16384];
    char path[300];
    mount("pstore", "/sys/fs/pstore", "pstore", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
    DIR *dir = opendir("/sys/fs/pstore");
    for (struct dirent *item; dir && (item = readdir(dir));) {
        if (strncmp(item->d_name, "dmesg-ramoops", 13)) continue;
        snprintf(path, sizeof path, "/sys/fs/pstore/%s", item->d_name);
        if (slurp(path, text, sizeof text) > 0) {
            char *save;
            for (char *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save))
                if (!strstr(line, "serialno")) line_out("crash ", line);
        }
        unlink(path);
    }
    if (dir) closedir(dir);
}

static void say_where(pid_t child)
{
    char path[48], text[1024];
    snprintf(path, sizeof path, "/proc/%d/stack", child);
    if (slurp(path, text, sizeof text) <= 0) return;
    char *save;
    for (char *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) line_out("stack ", line);
}

static _Noreturn void finish(void)
{
    sync();
    reboot(RB_POWER_OFF);
    for (;;) pause();
}

/* The program on the computer answers GO. Without one the test runs all the
 * same and repeats its report at the end. */
static void wait_for_reader(int watchdog)
{
    struct termios raw;
    if (!tcgetattr(port, &raw)) {
        cfmakeraw(&raw);
        raw.c_cflag |= CLOCAL | CREAD;
        tcsetattr(port, TCSANOW, &raw);
    }
    char last = 0, c;
    for (long end = seconds() + LISTEN_S; seconds() < end;) {
        line_out("", watchdog < 0 ? "hello 1, no watchdog" : "hello 1");
        struct pollfd p = {.fd = port, .events = POLLIN};
        for (int i = 0; i < 10; ++i) {
            if (watchdog >= 0 && write(watchdog, "", 1) < 0) { /* it restarts then */ }
            if (poll(&p, 1, 100) > 0 && p.revents != POLLIN) usleep(100000);
            while (read(port, &c, 1) == 1) {
                if (last == 'G' && c == 'O') return;
                last = c;
            }
        }
        recorded = 0;
    }
}

static int open_port(void)
{
    if (!strcmp(board->compatible, "linux,dummy-virt")) return open("/dev/console", O_RDWR | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    for (int i = 0; i < 100; ++i, usleep(100000)) {
        DIR *dir = opendir("/sys/class/udc");
        struct dirent *item;
        bool found = false;
        while (dir && (item = readdir(dir))) found |= item->d_name[0] != '.';
        if (dir) closedir(dir);
        if (found) break;
    }
    pid_t child = fork();
    if (!child) {
        execl("/bin/openflip-serial", "openflip-serial", (char *)NULL);
        _exit(127);
    }
    int status, fd = -1;
    if (child < 0 || waitpid(child, &status, 0) != child || status) return -1;
    for (int i = 0; fd < 0 && i < 50; ++i, usleep(100000))
        fd = open("/dev/ttyGS0", O_RDWR | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    return fd;
}

int main(void)
{
    const unsigned long quiet = MS_NOSUID | MS_NODEV | MS_NOEXEC;
    char text[1024] = "";
    if (getpid() != 1) return 2;
    if ((mount("devtmpfs", "/dev", "devtmpfs", MS_NOSUID, "mode=755") && errno != EBUSY) ||
        mount("proc", "/proc", "proc", quiet, NULL) || mount("sysfs", "/sys", "sysfs", quiet, NULL)) finish();
    if (slurp("/proc/device-tree/compatible", text, sizeof text) <= 0) finish();
    for (size_t i = 0; i < sizeof boards / sizeof *boards; ++i)
        if (!strcmp(text, boards[i].compatible)) board = &boards[i];
    if (!board || slurp("/proc/sys/kernel/osrelease", text, sizeof text) <= 0 || strcmp(text, RELEASE "\n")) finish();

    /* A phone that hangs restarts into its loader after this many seconds. */
    int watchdog = open("/dev/watchdog0", O_WRONLY | O_CLOEXEC);
    if (watchdog >= 0) ioctl(watchdog, WDIOC_SETTIMEOUT, &(int){30});
    if ((port = open_port()) < 0) finish();

    wait_for_reader(watchdog);
    last_crash();

    int kmsg = open("/dev/kmsg", O_RDONLY | O_NONBLOCK | O_CLOEXEC), lines[2], answers[2];
    if (kmsg >= 0) kernel_lines(kmsg, false);
    if (pipe2(lines, O_CLOEXEC) || pipe2(answers, O_CLOEXEC)) finish();
    pid_t child = fork();
    if (child < 0) finish();
    if (!child) {
        out = lines[1];
        answer = answers[0];
        work();
    }
    close(lines[1]);
    close(answers[0]);
    char line[512];
    size_t used = 0;
    long start = seconds(), heard = start;
    for (bool open_ended = true; open_ended;) {
        struct pollfd p[2] = {{.fd = lines[0], .events = POLLIN}, {.fd = kmsg, .events = POLLIN}};
        if (watchdog >= 0 && write(watchdog, "", 1) < 0) { /* it restarts then */ }
        poll(p, kmsg >= 0 ? 2 : 1, 500);
        if (kmsg >= 0) kernel_lines(kmsg, true);
        if (p[0].revents) {
            ssize_t n = read(lines[0], text, sizeof text);
            if (n <= 0) open_ended = false;
            else heard = seconds();
            for (ssize_t i = 0; i < n; ++i) {
                if (text[i] != '\n') {
                    if (used < sizeof line - 1) line[used++] = text[i];
                    continue;
                }
                line[used] = 0;
                if (!used) continue;
                used = 0;
                if (kmsg >= 0) kernel_lines(kmsg, true);
                line_out("", line);
                sent(10);
                if (write(answers[1], "", 1) != 1) open_ended = false;
            }
        }
        if (open_ended && (seconds() - heard > STUCK_S || seconds() - start > TOTAL_S)) {
            line_out("", seconds() - heard > STUCK_S ? "fail stuck" : "fail out of time");
            say_where(child);
            kill(child, SIGKILL);
            break;
        }
    }
    int status;
    if (waitpid(child, &status, WNOHANG) == child && WIFSIGNALED(status)) line_out("", "fail the test itself crashed");
    usleep(300000);
    if (kmsg >= 0) kernel_lines(kmsg, true);
    line_out("", "end");
    /* Once more in one piece, for a reader that came late. */
    sent(50);
    transmit(record);
    transmit(TAG "off\r\n");
    sent(50);
    usleep(300000);
    finish();
}
