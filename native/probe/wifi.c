// TA-1168 early init, after the paired read-only runtime is mounted.
#define _GNU_SOURCE
#include "saved-wifi.h"
#include "voltage.h"
#include "../power.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <net/if.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

int prepare_checked_wifi(int port);

// USB takes the time and the owner's saved test network. No URLs or commands.
static bool sync_utc(int port)
{
    struct termios raw;
    if (tcgetattr(port, &raw)) return false;
    cfmakeraw(&raw);
    if (tcsetattr(port, TCSAFLUSH, &raw) || dprintf(port, "OPENFLIP_WIFI_CLOCK\n") < 0) return false;
    char input[sizeof("OPENFLIP_UTC 0000000000\n") - 1];
    size_t used = 0;
    struct pollfd peer = {.fd = port, .events = POLLIN};
    for (int i = 0; i < 32 && used < sizeof input; ++i) {
        if (poll(&peer, 1, 125) <= 0) continue;
        ssize_t n = read(port, input + used, sizeof input - used);
        if (n <= 0) return false;
        used += n;
    }
    if (used != sizeof input || memcmp(input, "OPENFLIP_UTC ", 13) || input[23] != '\n') return false;
    int64_t epoch = 0;
    for (int i = 13; i < 23; ++i) {
        if (input[i] < '0' || input[i] > '9') return false;
        epoch = epoch * 10 + input[i] - '0';
    }
    return epoch >= 1735689600 && epoch < 2114380800 &&
           !clock_settime(CLOCK_REALTIME, &(struct timespec){.tv_sec = epoch});
}

static bool pronto_running(void)
{
    DIR *dir = opendir("/sys/class/remoteproc");
    if (!dir) return false;
    bool ok = false;
    struct dirent *e;
    while (!ok && (e = readdir(dir))) {
        if (strncmp(e->d_name, "remoteproc", 10)) continue;
        int fd = openat(dirfd(dir), e->d_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd < 0) continue;
        char name[96] = {0}, state[32] = {0};
        int node = openat(fd, "device/of_node/compatible", O_RDONLY | O_CLOEXEC);
        int status = openat(fd, "state", O_RDONLY | O_CLOEXEC);
        ok = node >= 0 && status >= 0 && read(node, name, sizeof name - 1) > 0 &&
             !strcmp(name, "qcom,pronto-v3-pil") && read(status, state, sizeof state - 1) > 0 &&
             !strcmp(state, "running\n");
        if (status >= 0) close(status);
        if (node >= 0) close(node);
        close(fd);
    }
    closedir(dir);
    return ok;
}

static int raise_wlan(void)
{
    int sock = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (sock < 0) return errno;
    struct ifreq iface = {.ifr_name = "wlan0"};
    int rc = ioctl(sock, SIOCGIFFLAGS, &iface);
    if (!rc) {
        iface.ifr_flags |= IFF_UP;
        rc = ioctl(sock, SIOCSIFFLAGS, &iface);
    }
    if (!rc) rc = ioctl(sock, SIOCGIFFLAGS, &iface);
    int error = rc ? errno : (iface.ifr_flags & IFF_UP) ? 0 : ENETDOWN;
    close(sock);
    return error;
}

static int bring_up(int port)
{
    int result = prepare_checked_wifi(port);
    if (result) return result;
    // Control and WLAN drivers must be ready before the PIL starts Pronto.
    static const char *const modules[] = {"qcom_common", "qcom_pil_info", "mdt_loader",
                                         "wcnss_ctrl", "wcn36xx", "qcom_wcnss_pil"};
    dprintf(port, "OPENFLIP_WIFI 1 0 0\n");
    for (unsigned i = 0; i < sizeof modules / sizeof *modules; ++i) {
        char path[96];
        snprintf(path, sizeof path, "/usr/lib/openflip-wifi/%s.ko", modules[i]);
        int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0 || syscall(SYS_finit_module, fd, "", 0)) {
            dprintf(port, "OPENFLIP_WIFI 2 %u %d\n", i + 1, errno);
            if (fd >= 0) close(fd);
            return 3;
        }
        close(fd);
    }
    for (int i = 0; i < 100; ++i) {
        bool running = pronto_running();
        bool phy = !access("/sys/class/net/wlan0/phy80211", F_OK);
        if (i % 5 == 0) dprintf(port, "OPENFLIP_WIFI 3 %d %d\n", running, phy);
        if (running && phy) {
            int error = raise_wlan();
            dprintf(port, "OPENFLIP_WIFI 4 %d %d\n", !error, error);
            return error ? 5 : 0;
        }
        usleep(200000);
    }
    return 4;
}

// Join the network that the computer holds, if it has one. 0 once it is online,
// 20 and the radio's result if only the radio started, else 19.
static int join_saved(int port)
{
    char line[SAVED_WIFI_LINE];
    size_t length = saved_wifi_ask(port, line);
    if (!length) return 19;
    pid_t worker = fork();
    if (!worker) {
        alarm(70);
        int radio = bring_up(port), feed[2], status = 0;
        dprintf(port, "OPENFLIP_WIFI 7 %d 0\n", radio);
        if (radio || pipe2(feed, O_CLOEXEC)) _exit(20 + radio);
        pid_t helper = fork();
        if (!helper) {
            if (dup2(feed[0], STDIN_FILENO) < 0) _exit(1);
            char *args[] = {"/usr/bin/openflip-wifi-connect", NULL}, *env[] = {NULL};
            execve(args[0], args, env);
            _exit(1);
        }
        close(feed[0]);
        bool sent = helper > 0 && write(feed[1], line, length) == (ssize_t)length;
        explicit_bzero(line, sizeof line);
        close(feed[1]);
        if (helper > 0) while (waitpid(helper, &status, 0) < 0 && errno == EINTR) {}
        int code = sent && WIFEXITED(status) ? WEXITSTATUS(status) : 1;
        dprintf(port, "OPENFLIP_WIFI 10 %d 0\n", code);
        _exit(code ? 20 : 0);
    }
    explicit_bzero(line, sizeof line);
    int status = 0;
    if (worker > 0) while (waitpid(worker, &status, 0) < 0 && errno == EINTR) {}
    return worker > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : 24;
}

// Show Welcome immediately. The UI can request the radio exactly once, with
// a single byte over a private socket. Offline boots never read the firmware.
static _Noreturn void first_run(int port)
{
    // The runtime sender is still attached at this point. Never wait for
    // the owner to select a network before requesting the TLS clock.
    bool clock_set = sync_utc(port);
    dprintf(port, "OPENFLIP_WIFI 8 %d 0\n", clock_set);
#ifdef OPENFLIP_CAMERA
    // Register the V4L2 endpoint only. The sensor powers up at STREAMON.
    // An optional camera failure must not prevent keypad setup.
    int camera = open("/usr/lib/openflip-camera/msm8905-cam.ko", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    int error = camera < 0 || syscall(SYS_finit_module, camera, "", 0) ? errno : 0;
    if (camera >= 0) close(camera);
    dprintf(port, "OPENFLIP_CAMERA 1 %d\n", error);
#endif
    int saved = clock_set ? join_saved(port) : 19;
    if (!saved) _exit(0);
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair)) _exit(8);
    pid_t radio = fork();
    if (radio < 0) _exit(8);
    if (!radio) {
        close(pair[0]);
        char request;
        alarm(240);
        if (recv(pair[1], &request, 1, MSG_TRUNC) != 1 || request != 'W') _exit(0);
        alarm(40);
        dprintf(port, "OPENFLIP_WIFI 0 0 0\n");
        int code = saved == 19 ? bring_up(port) : saved - 20;   // its modules load once
        if (!code && !clock_set) code = 7;
        dprintf(port, "OPENFLIP_WIFI 7 %d 0\n", code);
        char reply = code ? '0' + code : 'Y';
        send(pair[1], &reply, 1, MSG_NOSIGNAL);
        _exit(code);
    }
    close(pair[1]);
    if (dup2(pair[0], STDIN_FILENO) < 0) _exit(8);
    close(pair[0]);
    dprintf(port, "OPENFLIP_WIFI 6 1 0\n");
    alarm(240);
    execl("/usr/bin/openflip-shell", "openflip-shell", "--first-run", (char *)NULL);
    _exit(8);
}

#ifdef OPENFLIP_VIDEO_TEST
// Run independently of onboarding and the power checks. No camera, sound,
// input, USB or network data is needed for the synthetic VP8 frames.
static pid_t start_video_test(int port)
{
    pid_t pid = fork();
    if (pid) return pid;
    alarm(12);
    close(port);
    int null = open("/dev/null", O_RDWR);
    if (null < 0) _exit(125);
    for (int fd = 0; fd <= 2; ++fd)
        if (dup2(null, fd) < 0) _exit(125);
    if (null > 2) close(null);
    if (setgroups(0, NULL) || setgid(988) || setuid(988) ||
        prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)) _exit(125);
    char *args[] = {"/usr/bin/openflip-video-test", NULL};
    char *env[] = {"LD_LIBRARY_PATH=/usr/lib/openflip-video",
                   "GST_PLUGIN_SYSTEM_PATH_1_0=/usr/lib/openflip-video/plugins",
                   "GST_REGISTRY_FORK=no", "GST_REGISTRY_1_0=/nonexistent/registry.bin",
                   "HOME=/nonexistent", "LC_ALL=C", NULL};
    execve(args[0], args, env);
    _exit(126);
}
#endif

bool wifi_start(void)
{
    int port = open("/dev/ttyGS0", O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (port < 0) return false;
    pid_t child = -1;
#ifdef OPENFLIP_VIDEO_TEST
    pid_t video = -1;
#endif
    int result = 6;
    for (int i = 0; i < 2850; ++i) {
        if (!(i % 10)) {
            struct power_snapshot sample;
            char pair[64];
            int status = web_voltage(pair, &sample);
            char bms[BMS_RECORD_SIZE];
            web_bms_record(bms, &sample);
            if (status) {
                dprintf(port, "%sOPENFLIP_WEB_POWER_STOP %d %d %d\n",
                        bms, status, sample.voltage_uv, sample.usb_online);
                break;
            }
            dprintf(port, "%s%s\n", bms, pair);
        }
        if (!i) {
            child = fork();
            if (!child) first_run(port);
            if (child < 0) break;
#ifdef OPENFLIP_VIDEO_TEST
            video = start_video_test(port);
            if (video < 0) dprintf(port, "OPENFLIP_VIDEO 127 0\n");
#endif
        }
        int status;
#ifdef OPENFLIP_VIDEO_TEST
        if (video > 0 && waitpid(video, &status, WNOHANG) == video) {
            int code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
            dprintf(port, "OPENFLIP_VIDEO %d %d\n", code, code ? 0 : 12);
            video = -1;
        }
#endif
        pid_t done = waitpid(child, &status, WNOHANG);
        if (done == child) {
            result = WIFEXITED(status) ? WEXITSTATUS(status) : 6;
            child = -1;
            break;
        }
        if (done < 0 && errno != EINTR) break;
        usleep(100000);
    }
    if (child > 0) kill(child, SIGKILL);
#ifdef OPENFLIP_VIDEO_TEST
    if (video > 0) {
        kill(video, SIGKILL);
        waitpid(video, NULL, 0);
        dprintf(port, "OPENFLIP_VIDEO 137 0\n");
    }
#endif
    if (result == 0) {
        // Only a successful address and DNS check can switch the shell to Browser.
        int fd = open("/openflip-online", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
        if (fd >= 0) close(fd);
        else result = 9;
    } else if (result == 10) {
        dprintf(port, "OPENFLIP_WIFI 6 0 0\n");
        result = 0; // User skipped setup. The saved page remains available.
    }
    dprintf(port, "OPENFLIP_WIFI 5 %d 0\n", result);
    usleep(200000);
    close(port);
    return result == 0;
}
