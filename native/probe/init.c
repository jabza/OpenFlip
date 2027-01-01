// First-boot diagnostic only. Never mount or open physical storage.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/loop.h>
#include <linux/magic.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/ioctl.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <termios.h>
#include <unistd.h>

void probe_storage(void);

static const char *modules[] = {
    "pm8916_bms_vm", "pm8916_lbc", "mux-core", "mux-gpio", "spi-mux",
    "drm_dma_helper", "drm_mipi_dbi", "panel-mipi-dbi",
    "matrix-keymap", "matrix_keypad", "libcomposite", "u_serial", "usb_f_acm", NULL
};

static int run(const char *tool, const char *arg, const char *extra)
{
    pid_t child = fork();
    if (child < 0) return -1;
    if (!child) {
        execl(tool, tool, arg, extra, (char *)NULL);
        _exit(127);
    }
    for (int i = 0; i < 100; ++i) {
        int status;
        if (waitpid(child, &status, WNOHANG) == child)
            return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        usleep(30000);
    }
    kill(child, SIGKILL);
    return -1;
}

static void finish(void)
{
    puts("OpenFlip diagnostic complete. Powering off.");
    reboot(RB_POWER_OFF);
    for (;;) pause();
}

static int subscribe(void)
{
    int p[2];
    if (pipe2(p, O_CLOEXEC)) return -1;
    pid_t child = fork();
    if (!child) {
        if (dup2(p[1], STDOUT_FILENO) < 0) _exit(126);
        execl("/bin/openflip-input", "openflip-input", (char *)NULL);
        _exit(127);
    }
    close(p[1]);
    if (child < 0) { close(p[0]); return -1; }
    return p[0];
}

static bool valid_file(const char *path, off_t exact)
{
    struct stat st;
    return !stat(path, &st) && S_ISREG(st.st_mode) && st.st_size > 0 && (!exact || st.st_size == exact);
}

static int probe_modules(bool load)
{
    int failures = 0;
    for (int i = 0; modules[i]; ++i) {
        char path[100];
        snprintf(path, sizeof path, "/modules/%s.ko", modules[i]);
        if (!valid_file(path, 0)) { ++failures; continue; }
        if (!load) continue;
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0 || (syscall(SYS_finit_module, fd, "", 0) && errno != EEXIST)) {
            perror(path);
            ++failures;
        }
        if (fd >= 0) close(fd);
    }
    return failures;
}

// In the compressed variant, /usr exists only in the supplied initramfs file.
// Both kernels have loop support. Only the phone needs the filesystem module.
static bool mount_ram_usr(bool guest)
{
    if (!guest) {
        int module = open("/modules/squashfs.ko", O_RDONLY | O_CLOEXEC);
        if (module < 0) return false;
        int rc = syscall(SYS_finit_module, module, "", 0);
        close(module);
        if (rc) return false;
    }
    int image = open("/usr.squashfs", O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (image < 0) return false;
    struct statfs fs;
    struct stat st;
    bool ram = !fstat(image, &st) && S_ISREG(st.st_mode) && !fstatfs(image, &fs) &&
               ((unsigned)fs.f_type == RAMFS_MAGIC || fs.f_type == TMPFS_MAGIC);
    int loop = ram ? open("/dev/loop0", O_RDONLY | O_CLOEXEC | O_NOFOLLOW) : -1;
    struct loop_config config = {.fd = image, .info.lo_flags = LO_FLAGS_READ_ONLY | LO_FLAGS_AUTOCLEAR};
    struct statvfs flags;
    bool ok = loop >= 0 && !ioctl(loop, LOOP_CONFIGURE, &config) &&
              !mount("/dev/loop0", "/usr", "squashfs", MS_RDONLY | MS_NODEV | MS_NOSUID, NULL) &&
              !statfs("/usr", &fs) && fs.f_type == SQUASHFS_MAGIC &&
              !statvfs("/usr", &flags) && (flags.f_flag & ST_RDONLY) &&
              valid_file("/usr/lib/systemd/systemd", 0) && valid_file("/usr/bin/openflip-shell", 0);
    if (loop >= 0) close(loop);
    close(image);
    return ok;
}

static void start_system(bool test)
{
    const char *unit = test ? "--unit=openflip-test.service" : "--unit=openflip.service";
    execl("/usr/lib/systemd/systemd", "systemd", "--system", unit,
          "--show-status=no", test ? "--log-target=console" : "--log-target=kmsg",
          test ? "--log-level=info" : "--log-level=warning", (char *)NULL);
    perror("start systemd");
    finish();
}

static void test_guest(void)
{
    if (probe_modules(false) ||
        !valid_file("/lib/firmware/nokia,beatles-gc9305-panel.bin", 100) ||
        !valid_file("/screens/splash.rgb565", 240*320*2) ||
        !valid_file("/screens/probe.rgb565", 240*320*2) ||
        (!valid_file("/usr/lib/systemd/systemd", 0) && valid_file("/bin/openflip-shell", 0) &&
         run("/bin/openflip-shell", "--self-test", NULL)) ||
        run("/bin/openflip-input", "--self-test", NULL) ||
        run("/bin/openflip-display", "--self-test", NULL) ||
        run("/bin/openflip-serial", "--dry-run", NULL))
        puts("OPENFLIP_PROBE_FAIL");
    else {
        puts("OPENFLIP_PROBE_OK");
        if (valid_file("/usr/lib/systemd/systemd", 0)) start_system(true);
    }
    finish();
}

static long seconds(void)
{
    struct timespec now = {0};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec;
}

static void screen_report(int serial, int result)
{
    int fb = open("/dev/fb0", O_RDONLY | O_CLOEXEC);
    struct fb_fix_screeninfo f = {0};
    struct fb_var_screeninfo v = {0};
    int error = 0;
    if (fb < 0 || ioctl(fb, FBIOGET_FSCREENINFO, &f) || ioctl(fb, FBIOGET_VSCREENINFO, &v))
        error = errno;
    if (fb >= 0) close(fb);
    dprintf(serial, "OPENFLIP_FB %d %d %u %u %u %u %u %u %u %u %u %u\r\n",
            result, error, v.xres, v.yres, v.bits_per_pixel, f.line_length, f.smem_len,
            f.visual, v.rotate, v.xoffset, v.yoffset, v.vmode);
}

static void monitor(int failures)
{
    int serial = -1;
    int result = -2;
    unsigned keys = 0, switches = 0;
    struct pollfd stream = { .fd = subscribe(), .events = POLLIN };
    long end = seconds() + 120, next = 0;
    bool display = false;
    char line[256];
    size_t n = 0;
    while (seconds() < end) {
        if (seconds() >= next) {
            next = seconds() + 3;
            if (serial < 0)
                serial = open("/dev/ttyGS0", O_WRONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
            if (!display && !access("/dev/fb0", F_OK)) {
                result = run("/bin/openflip-display", "/screens/splash.rgb565", NULL);
                if (!result) {
                    sleep(2);
                    result = run("/bin/openflip-display", "/screens/probe.rgb565", "0");
                    display = result == 0;
                }
            }
            if (serial >= 0) {
                screen_report(serial, result);
                int ret = dprintf(serial, "OPENFLIP_RAM nokia-beatles modules_failed=%d display=%d key_presses=%u switches=%u remaining=%ld\r\n",
                                  failures, display, keys, switches, end-seconds());
                if (ret < 0) { close(serial); serial = -1; }
            }
        }
        if (poll(&stream, 1, 200) <= 0) continue;
        char buf[512];
        ssize_t size = read(stream.fd, buf, sizeof buf);
        if (size <= 0) { close(stream.fd); stream.fd = -1; continue; }
        bool changed = false;
        for (ssize_t i = 0; i < size; ++i) {
            if (buf[i] != '\n') {
                if (n+1 < sizeof line) line[n++] = buf[i];
                continue;
            }
            line[n] = 0;
            n = 0;
            if (strstr(line, " EV_KEY ") && strstr(line, " value=1")) { keys++; changed = true; }
            if (strstr(line, " EV_SW ")) { switches++; changed = true; }
        }
        if (display && changed) {
            char count[20];
            snprintf(count, sizeof count, "%u", keys+switches);
            result = run("/bin/openflip-display", "/screens/probe.rgb565", count);
            display = result == 0;
        }
    }
}

int main(void)
{
    if (getpid() != 1) return 2;
    if (mount("devtmpfs", "/dev", "devtmpfs", MS_NOSUID, NULL) && errno != EBUSY) finish();
    int fd = open("/dev/console", O_RDWR);
    if (fd >= 0) {
        for (int i = 0; i < 3; ++i) dup2(fd, i);
        if (fd > 2) close(fd);
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    const unsigned long flags = MS_NOEXEC | MS_NODEV | MS_NOSUID;
    if (mount("proc", "/proc", "proc", flags, NULL) || mount("sysfs", "/sys", "sysfs", flags, NULL)) finish();
    char board[160] = {0};
    fd = open("/sys/firmware/devicetree/base/compatible", O_RDONLY);
    if (fd < 0 || read(fd, board, sizeof board - 1) <= 0) finish();
    close(fd);
    bool guest = !strcmp(board, "linux,dummy-virt");
    struct utsname info;
    if (!guest && (strcmp(board, "nokia,beatles") || uname(&info) || strcmp(info.release, "6.12.1-msm8916"))) {
        puts("Unsupported board or kernel");
        finish();
    }
    if (valid_file("/usr.squashfs", 0)) {
        if (!mount_ram_usr(guest)) {
            puts("OPENFLIP_PROBE_FAIL compressed /usr");
            finish();
        }
        puts("OPENFLIP_USR_RO_OK");
    }
    if (guest) test_guest();
    // Keep diagnostic key presses out of the framebuffer console.
    int tty = open("/dev/tty1", O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (tty >= 0) {
        struct termios settings;
        if (!tcgetattr(tty, &settings)) {
            settings.c_lflag &= ~(ECHO | ECHONL);
            tcsetattr(tty, TCSAFLUSH, &settings);
        }
        close(tty);
    }
    int failures = probe_modules(true);
    for (int attempt = 0; attempt < 40; attempt++) {
        DIR *dir = opendir("/sys/class/udc");
        bool ready = false;
        if (dir) {
            struct dirent *item;
            while ((item = readdir(dir)) != NULL)
                if (item->d_name[0] != '.') ready = true;
            closedir(dir);
        }
        if (ready) break;
        usleep(100000);
    }
    if (run("/bin/openflip-serial", NULL, NULL)) puts("No USB diagnostic channel");
    // The optional interactive image falls back to the known diagnostic
    // if the panel, keypad or LVGL cannot start. Never mount internal storage.
    if (!failures && valid_file("/usr/lib/systemd/systemd", 0)) {
        probe_storage();
        if (valid_file("/lib/firmware/nokia,beatles-gc9305-ext-panel.bin", 49) &&
            mount("debugfs", "/sys/kernel/debug", "debugfs", flags, "mode=0700") && errno != EBUSY)
            puts("No cover panel controls");
        start_system(false);
    }
    if (!failures && valid_file("/bin/openflip-shell", 0)) {
        pid_t child = fork();
        if (child == 0) {
            execl("/bin/openflip-shell", "openflip-shell", "--handset", (char *)NULL);
            _exit(127);
        }
        if (child > 0) {
            long end = seconds() + 315;
            int status;
            for (;;) {
                pid_t result = waitpid(child, &status, WNOHANG);
                if (result == child) {
                    if (WIFEXITED(status) && !WEXITSTATUS(status)) finish();
                    break;
                }
                if (result < 0 && errno != EINTR) finish();
                if (seconds() >= end) {
                    kill(child, SIGKILL);
                    finish();
                }
                usleep(200000);
            }
        }
    }
    monitor(failures);
    finish();
    return 0;
}
