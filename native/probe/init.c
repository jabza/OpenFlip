// Only the inventory and Wi-Fi profiles mount factory filesystems read-only.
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
#ifdef OPENFLIP_FIRMWARE_COPY
int copy_checked_firmware(void);
#endif
#ifdef OPENFLIP_WEB_RAM
#if !defined(OPENFLIP_PARITY) || defined(OPENFLIP_FIRMWARE_COPY) || defined(OPENFLIP_RADIO_INVENTORY)
#error "The RAM web trial cannot run the inventory or export profiles"
#endif
bool mount_web_ram(bool guest, bool (*mount_image)(int));
#endif
#ifdef OPENFLIP_WIFI
#ifndef OPENFLIP_WEB_RAM
#error "Wi-Fi requires the verified RAM runtime and voltage checks"
#endif
bool wifi_start(void);
#endif

#ifdef OPENFLIP_PARITY
static const bool builtin = true;
static const char phone_release[] = "6.18.71-openflip";
#else
static const bool builtin = false;
static const char phone_release[] = "6.12.1-msm8916";
#endif

static const char *modules[] = {
    "pm8916_bms_vm", "pm8916_lbc", "mux-core", "mux-gpio", "spi-mux",
    "drm_dma_helper", "drm_mipi_dbi", "panel-mipi-dbi",
    "matrix-keymap", "matrix_keypad", "libcomposite", "u_serial", "usb_f_acm", NULL
};

#ifdef OPENFLIP_VADC_SCREEN
#include "voltage.h"
#include "../power.h"
#endif

#if defined(OPENFLIP_VADC_SCREEN) || defined(OPENFLIP_WEB_RAM)
/* With fbcon disabled, registering fb0 does not commit the DRM mode.
 * Request the existing inner panel once, including for a stop screen. */
static bool activate_inner_panel(void)
{
    int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    struct fb_var_screeninfo v;
    bool ok = !ioctl(fd, FBIOGET_VSCREENINFO, &v) && v.xres == 240 && v.yres == 320 &&
              (v.bits_per_pixel == 16 || v.bits_per_pixel == 32) &&
              !ioctl(fd, FBIOBLANK, FB_BLANK_UNBLANK);
    close(fd);
    return ok;
}
#endif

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

static _Noreturn void finish(void)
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
    if (builtin) return 0;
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

// Caller retains the image descriptor. The loop device pins its RAM backing.
static bool mount_ram_image(int image)
{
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
    return ok;
}

#ifndef OPENFLIP_WEB_RAM
static bool mount_ram_usr(bool guest)
{
    if (!guest && !builtin) {
        int module = open("/modules/squashfs.ko", O_RDONLY | O_CLOEXEC);
        if (module < 0) return false;
        int rc = syscall(SYS_finit_module, module, "", 0);
        close(module);
        if (rc) return false;
    }
    int image = open("/usr.squashfs", O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (image < 0) return false;
    bool ok = mount_ram_image(image);
    close(image);
    return ok;
}
#endif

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
#ifdef OPENFLIP_VADC
    // QEMU has no PMIC. Exercise the real reader's missing-supply path.
#ifdef OPENFLIP_VADC_SCREEN
    char record[64];
    if (voltage_record(record, NULL) != VOLT_NO_BMS || run("/bin/openflip-voltage-screen", "--self-test", NULL)) {
#else
    if (run("/bin/openflip-voltage", NULL, NULL) != 2) {
#endif
        puts("OPENFLIP_PROBE_FAIL voltage guard");
        finish();
    }
    puts("OPENFLIP_VADC_NO_BATTERY_OK");
#endif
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

#ifdef OPENFLIP_VADC_SCREEN
// Hold the first stable changed pair for a photo. Only drawing pauses.
// The caller continues checking both voltage channels and USB every cycle.
struct voltage_capture {
    long start, deadline;
    int first_uv;
    char previous[64];
    bool held;
};

static bool capture_pair(struct voltage_capture *capture, long now, const char *record,
                         const struct power_snapshot *sample, char detail[128])
{
    if (capture->held) return false;
    if (!capture->first_uv) capture->first_uv = sample->voltage_uv;
    if (sample->voltage_uv != capture->first_uv) {
        capture->held = true;
        capture->deadline = now + 15;
    }
    // The last complete pair gives context even if a read straddled the change.
    snprintf(detail, 128, "%s %d %d %ld%s%s", capture->held ? "changed" : "initial",
             sample->ocv_uv > 0 && sample->ocv_uv <= 9999999 ? sample->ocv_uv : 0,
             sample->limit_uv > 0 ? sample->limit_uv : 0, now - capture->start,
             capture->held ? " " : "", capture->held ? capture->previous : "");
    if (!capture->held) snprintf(capture->previous, sizeof capture->previous, "%s", record);
    return true;
}
#endif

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
    if (uname(&info) || (!guest && strcmp(board, "nokia,beatles")) ||
        ((!guest || builtin) && strcmp(info.release, phone_release))) {
        puts("Unsupported board or kernel");
        finish();
    }
    if (builtin) puts("OPENFLIP_PARITY_OK");
#ifdef OPENFLIP_WEB_RAM
    if (guest) {
        if (!mount_web_ram(true, mount_ram_image)) {
            puts("OPENFLIP_PROBE_FAIL web /usr");
            finish();
        }
        puts("OPENFLIP_USR_RO_OK");
    }
#else
#ifdef OPENFLIP_VADC_SCREEN
    if (guest && valid_file("/usr.squashfs", 0)) {
#else
    if (valid_file("/usr.squashfs", 0)) {
#endif
        if (!mount_ram_usr(guest)) {
            puts("OPENFLIP_PROBE_FAIL compressed /usr");
            finish();
        }
        puts("OPENFLIP_USR_RO_OK");
    }
#endif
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
#ifdef OPENFLIP_VADC_SCREEN
    // Let the display report handoff even if the ADC never probes. USB ACM
    // and the ordinary system session are deliberately absent from this path.
    const char *display = "/bin/openflip-voltage-screen";
    if (failures) finish();
    long deadline = seconds() + 4;
    char record[64];
    struct power_snapshot sample;
    int result = voltage_record(record, &sample);
    while (access("/dev/fb0", F_OK) && seconds() < deadline && result != VOLT_RANGE) {
        usleep(50000);
        result = voltage_record(record, &sample);
    }
    if (!activate_inner_panel()) finish();
    if (result == VOLT_USB_ON) {
        if (run(display, "unplug", NULL)) finish();
        while (result == VOLT_USB_ON && seconds() < deadline) {
            usleep(50000);
            result = voltage_record(record, &sample);
        }
    }
    // Only the very first sensor discovery can need a short probe delay.
    // Never retry a voltage warning, unknown USB state or cable return.
    if (result == VOLT_NO_ADC || result == VOLT_OK || result == VOLT_BMS_CHANGED) {
        if (run(display, "start", NULL)) finish();
        for (int i = 0; i < 10; ++i) {
            usleep(100000);
            result = voltage_record(record, &sample);
            if (result != VOLT_NO_ADC && result != VOLT_BMS_CHANGED) break;
        }
    }
    long start = seconds();
    struct voltage_capture capture = {.start = start, .deadline = start + 120};
    while (!result) {
        long now = seconds();
        if (now >= capture.deadline) break;
        char detail[128];
        if (capture_pair(&capture, now, record, &sample, detail) &&
            run(display, record, detail)) finish();
        usleep(950000);
        result = voltage_record(record, &sample);
        // A FIFO update between reads invalidates this pair. Resample once.
        if (result == VOLT_BMS_CHANGED) result = voltage_record(record, &sample);
    }
    if (result) {
        const char *reason = result == VOLT_RANGE ? "range" :
            result == VOLT_USB_ON ? "cable" : result == VOLT_USB_UNKNOWN ? "usb" :
            result == VOLT_NO_BMS ? "bms" : result == VOLT_NO_ADC ? "adc" : "unstable";
        char warning[40];
        if (result == VOLT_RANGE && sample.usb_online == 0 &&
            sample.voltage_uv > 0 && sample.voltage_uv <= 9999999 &&
            (sample.voltage_uv < BATTERY_MIN_UV || power_above_design(&sample))) {
            snprintf(warning, sizeof warning, "range %d", sample.voltage_uv);
            reason = warning;
        }
        run(display, "stop", reason);
        // Keep the message visible briefly only after the cable is removed.
        if (result != VOLT_USB_ON && result != VOLT_USB_UNKNOWN) usleep(1500000);
    }
    finish();
#endif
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
    int usb = run("/bin/openflip-serial", NULL, NULL);
    if (usb) puts("No USB diagnostic channel");
#if defined(OPENFLIP_VADC) && !defined(OPENFLIP_VADC_SCREEN)
    // Separate, short diagnostic. Never start the UI, systemd or web runtime.
    if (failures || usb) finish();
    int port = open("/dev/ttyGS0", O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (port < 0 || dup2(port, STDOUT_FILENO) < 0) finish();
    dprintf(port, "OPENFLIP_VADC_BEGIN\n");
    long deadline = seconds() + 12;
    for (int i = 0; i < 12; i++) {
        int code = run("/bin/openflip-voltage", NULL, NULL);
        if (code || seconds() >= deadline) {
            dprintf(port, "OPENFLIP_VADC_STOP %d\n", code > 0 ? code : 3);
            usleep(100000);
            finish();
        }
        if (i < 11) usleep(950000);
    }
    dprintf(port, "OPENFLIP_VADC_DONE\n");
    usleep(150000);
    finish();
#endif
#ifdef OPENFLIP_WEB_RAM
    if (failures || usb || !mount_web_ram(false, mount_ram_image) || !activate_inner_panel()) {
        puts("OPENFLIP_PROBE_FAIL web /usr");
        finish();
    }
#ifdef OPENFLIP_WIFI
    run("/bin/openflip-display", "/screens/splash.rgb565", NULL);
    if (!wifi_start()) finish();
#endif
    puts("OPENFLIP_USR_RO_OK");
#endif
#ifdef OPENFLIP_FIRMWARE_COPY
    // Standalone RAM image. No systemd, monitor, radio or disk mounts.
    if (failures || usb) finish();
    run("/bin/openflip-display", "/screens/splash.rgb565", NULL);
    pid_t copy = fork();
    if (copy == 0) _exit(copy_checked_firmware());
    if (copy > 0) {
        long deadline = seconds() + 1800;
        while (seconds() < deadline) {
            int status;
            pid_t done = waitpid(copy, &status, WNOHANG);
            if (done == copy || (done < 0 && errno != EINTR)) finish();
            usleep(200000);
        }
        kill(copy, SIGKILL);
    }
    finish();
#endif
    // The optional interactive image falls back to the known diagnostic
    // if the panel, keypad or LVGL cannot start.
    if (!failures && valid_file("/usr/lib/systemd/systemd", 0)) {
        probe_storage();
#ifndef OPENFLIP_COVER_DRIVER
        if (valid_file("/lib/firmware/nokia,beatles-gc9305-ext-panel.bin", 49) &&
            mount("debugfs", "/sys/kernel/debug", "debugfs", flags, "mode=0700") && errno != EBUSY)
            puts("No cover panel controls");
#endif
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
