// Opt-in, one-shot WPA2 client for the Nokia RAM trial. No credentials in argv.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <net/if.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CONFIG "/run/openflip-wifi.conf"
#define CARRIER "/sys/class/net/wlan0/carrier"
#define JOIN "OPENFLIP_JOIN "
enum result {
    OK, INPUT, CONFIG_ERROR = 3, SUPPLICANT, DHCP, ADDRESS, DNS, TIMEOUT, DECONFIG
};
enum { LIMIT_MS = 24000, JOIN_MS = 9000, CLEANUP_MS = 500,
       MAX_LINE = sizeof(JOIN) - 1 + 64 + 1 + 126 + 1 };

static int64_t now_ms(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return -1;
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int remaining(int64_t deadline)
{
    int64_t now = now_ms();
    return now < 0 || now >= deadline ? 0 : (int)(deadline - now);
}

static int receive_join(char *line, int64_t deadline)
{
    struct stat st;
    if (fstat(STDIN_FILENO, &st) || !S_ISFIFO(st.st_mode)) return INPUT;
    struct pollfd p = {.fd = STDIN_FILENO, .events = POLLIN};
    size_t length = 0;
    // Require EOF from the private pipe. Reject a second line, NUL or trailing bytes.
    while (length <= MAX_LINE) {
        int wait = remaining(deadline);
        if (!wait) return TIMEOUT;
        int ready = poll(&p, 1, wait);
        if (!ready) return TIMEOUT;
        if (ready == -1 && errno == EINTR) continue;
        if (ready < 0 || !(p.revents & (POLLIN | POLLHUP))) return INPUT;
        ssize_t n = read(p.fd, line + length, MAX_LINE + 1 - length);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return INPUT;
        if (!n) {
            if (!length || line[length - 1] != '\n' || memchr(line, 0, length)) return INPUT;
            line[length - 1] = 0;
            return OK;
        }
        length += (size_t)n;
    }
    return INPUT;
}

static bool prepare(const char *config, int size)
{
    struct statfs fs;
    if (geteuid() || statfs("/run", &fs) ||
        ((uint32_t)fs.f_type != TMPFS_MAGIC && (uint32_t)fs.f_type != RAMFS_MAGIC)) return false;
    int fd = open(CONFIG, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    struct stat st;
    bool ok = !fstat(fd, &st) && S_ISREG(st.st_mode) && !st.st_uid &&
              (st.st_mode & 07777) == 0600 && st.st_nlink == 1 &&
              write(fd, config, size) == size;
    if (!close(fd) && ok) return true;
    unlink(CONFIG);
    return false;
}

static const char hex[] = "0123456789abcdef";

// The caller has already checked the lowercase alphabet and even lengths.
static void decode(const char *text, unsigned char *bytes, size_t size)
{
    for (size_t i = 0; i < size; i++) {
        unsigned hi = strchr(hex, text[2*i]) - hex;
        unsigned lo = strchr(hex, text[2*i+1]) - hex;
        bytes[i] = hi * 16 + lo;
    }
}

static int configure(char *line)
{
    if (strncmp(line, JOIN, sizeof(JOIN)-1)) return INPUT;
    char *ssid = line + sizeof(JOIN)-1;
    size_t n = strspn(ssid, hex);
    if (n < 2 || n > 64 || n % 2 || ssid[n] != ' ') return INPUT;
    ssid[n] = 0;
    char *phrase = ssid + n + 1;
    size_t len = strspn(phrase, hex);
    if (len < 16 || len > 126 || len % 2 || phrase[len]) return INPUT;
    // Decode in place. main wipes the whole pipe record before any fork.
    decode(phrase, (unsigned char *)phrase, len/2);
    // The pinned supplicant 2.12 reads a PSK literally between the first
    // and final quotes. Its line reader first strips # outside paired
    // quotes. Reject that ambiguous case instead of truncating the secret.
    bool quoted = true;
    for (size_t i = 0; i < len/2; ++i) {
        unsigned char c = phrase[i];
        if (c < 32 || c > 126 || (c == '#' && !quoted)) return INPUT;
        if (c == '"') quoted = !quoted;
    }
    phrase[len/2] = 0;
    char config[256];
    int size = snprintf(config, sizeof config,
                        "network={\nssid=%s\nproto=RSN\nkey_mgmt=WPA-PSK\n"
                        "pairwise=CCMP\ngroup=CCMP\npsk=\"%s\"\n}\n", ssid, phrase);
    bool ok = size > 0 && size < (int)sizeof config && prepare(config, size);
    explicit_bzero(config, sizeof config);
    return ok ? OK : CONFIG_ERROR;
}

static bool valid_address(void)
{
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    struct ifreq req = {.ifr_name = "wlan0"};
    bool ok = !ioctl(fd, SIOCGIFFLAGS, &req) && (req.ifr_flags & IFF_UP) &&
              !ioctl(fd, SIOCGIFADDR, &req) && req.ifr_addr.sa_family == AF_INET;
    struct sockaddr_in ip;
    memcpy(&ip, &req.ifr_addr, sizeof ip);
    ok = ok && !ioctl(fd, SIOCGIFNETMASK, &req) && req.ifr_netmask.sa_family == AF_INET;
    struct sockaddr_in mask;
    memcpy(&mask, &req.ifr_netmask, sizeof mask);
    close(fd);
    uint32_t a = ntohl(ip.sin_addr.s_addr), hosts = ~ntohl(mask.sin_addr.s_addr);
    return ok && a >= 0x01000000 && a >> 24 != 127 && a >> 16 != 0xa9fe &&
           a < 0xe0000000 && mask.sin_addr.s_addr && hosts >= 3 && !(hosts & (hosts+1)) &&
           (a & hosts) && (a & hosts) != hosts;
}

static bool resolve(void)
{
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM};
    struct addrinfo *list = NULL;
    if (getaddrinfo("www.wikipedia.org", NULL, &hints, &list) || !list) return false;
    freeaddrinfo(list);
    return true;
}

static void child(int stage)
{
    if (setpgid(0, 0)) _exit(1);
    int fd = open("/dev/null", O_RDWR);
    if (fd < 0) _exit(1);
    for (int i = 0; i <= 2; i++) if (dup2(fd, i) < 0) _exit(1);
    if (close_range(3, ~0u, 0)) _exit(1);
    if (stage == DNS) _exit(resolve() ? 0 : 1);
    char *const supplicant[] = {
        "/usr/bin/wpa_supplicant", "-D", "nl80211", "-i", "wlan0", "-c", CONFIG, NULL
    };
    char *const client[] = {
        "/usr/bin/udhcpc", "-f", "-n", "-q", "-t", "6", "-T", "2",
        "-i", "wlan0", "-s", "/usr/bin/openflip-lease", NULL
    };
    char *const clear[] = {"/usr/bin/openflip-lease", "deconfig", NULL};
    char *const *args = stage == SUPPLICANT ? supplicant : stage == DHCP ? client : clear;
    char *const env[] = {"PATH=/usr/bin:/bin", stage == DECONFIG ? "interface=wlan0" : NULL, NULL};
    execve(args[0], args, env);
    _exit(1);
}

static void reap(pid_t pid)
{
    kill(pid, SIGKILL);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
}

static bool alive(pid_t *pid)
{
    pid_t result;
    do result = waitpid(*pid, NULL, WNOHANG); while (result < 0 && errno == EINTR);
    if (!result) return true;
    *pid = -1;
    return false;
}

static void stop_supplicant(pid_t pid, int64_t deadline)
{
    if (pid <= 0) return;
    kill(pid, SIGTERM);
    // Leave time for the deconfig hook if DHCP already ran.
    for (int i = 0; i < 10 && remaining(deadline) > 250; ++i) {
        if (!alive(&pid)) return;
        poll(NULL, 0, 20);
    }
    reap(pid);
}

static bool carrier(void)
{
    int fd = open(CARRIER, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    char data[4];
    bool up = read(fd, data, sizeof data) == 2 && !memcmp(data, "1\n", 2);
    close(fd);
    return up;
}

// Keep the foreground process as our own child until all checks succeed.
// The close event lets us remove the only config file before association.
static int associate(pid_t *pid, int64_t deadline)
{
    int status = CONFIG_ERROR;
    int watcher = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    if (watcher >= 0 && inotify_add_watch(watcher, CONFIG, IN_CLOSE_NOWRITE | IN_DONT_FOLLOW) >= 0) {
        *pid = fork();
        if (!*pid) child(SUPPLICANT);
        status = SUPPLICANT;
        struct pollfd p = {.fd = watcher, .events = POLLIN};
        while (*pid > 0 && alive(pid) && remaining(deadline)) {
            int rc = poll(&p, 1, 20);
            if (!rc || (rc < 0 && errno == EINTR)) continue;
            struct inotify_event event;
            if (rc > 0 && read(watcher, &event, sizeof event) == sizeof event &&
                (event.mask & IN_CLOSE_NOWRITE)) status = OK;
            break;
        }
    }
    if (watcher >= 0) close(watcher);
    if (unlink(CONFIG)) return CONFIG_ERROR;
    if (status) return status;
    while (alive(pid) && remaining(deadline)) {
        if (carrier()) return OK;
        poll(NULL, 0, 50);
    }
    return SUPPLICANT;
}

// Include the resolver in the same deadline, even if libc retries a lookup.
static int run(int stage, int64_t deadline)
{
    if (!remaining(deadline)) return TIMEOUT;
    pid_t pid = fork();
    if (pid < 0) return stage;
    if (!pid) child(stage);
    for (;;) {
        int status;
        pid_t done = waitpid(pid, &status, WNOHANG);
        if (done == pid)
            return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? OK : stage;
        if (done < 0 && errno != EINTR) return stage;
        int wait = remaining(deadline);
        if (!wait) {
            // Also stop a pending DHCP hook. The child may not have set its group yet.
            kill(-pid, SIGKILL);
            reap(pid);
            return TIMEOUT;
        }
        poll(NULL, 0, wait < 20 ? wait : 20);
    }
}

int main(int argc, char **argv)
{
    (void)argv;
    int64_t start = now_ms();
    if (start < 0 || argc != 1 || setrlimit(RLIMIT_CORE, &(struct rlimit){0,0}) ||
        signal(SIGCHLD, SIG_DFL) == SIG_ERR) return INPUT;
    int64_t deadline = start + LIMIT_MS - CLEANUP_MS;
    char line[MAX_LINE + 1];
    int status = receive_join(line, deadline);
    if (!status) status = configure(line);
    explicit_bzero(line, sizeof line);
    close(STDIN_FILENO);
    if (status) return status;
    pid_t wpa = -1;
    int64_t join = now_ms() + JOIN_MS;
    status = associate(&wpa, join < deadline ? join : deadline);
    bool requested = status == OK;
    if (!status) status = run(DHCP, deadline);
    if (!status && !valid_address()) status = ADDRESS;
    if (!status) status = run(DNS, deadline);
    if (!status && (!alive(&wpa) || !carrier())) status = SUPPLICANT;
    if (!status) return OK; // init inherits the running, credential-free command line.
    if (!remaining(deadline)) status = TIMEOUT;
    stop_supplicant(wpa, start + LIMIT_MS);
    if (requested) run(DECONFIG, start + LIMIT_MS);
    return status;
}
