// Exercise the real ARM helper and kernel in the isolated QEMU guest.
// This small test filter is separate from WebKit's own per-process policy.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <seccomp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#define REQUIRE(expr) do { if (!(expr)) { \
    fprintf(stderr, "OPENFLIP_BWRAP_FAIL line %d (%s)\n", __LINE__, #expr); \
    exit(1); } } while (0)

static const char *const namespaces[] = {"mnt", "user", "pid", "ipc", "net", "uts"};
#define COUNT (sizeof(namespaces) / sizeof(namespaces[0]))

static uintmax_t namespace_id(size_t i)
{
    char path[64];
    struct stat info;
    snprintf(path, sizeof(path), "/proc/self/ns/%s", namespaces[i]);
    REQUIRE(stat(path, &info) == 0);
    return info.st_ino;
}

int main(int argc, char **argv)
{
    REQUIRE(getuid() != 0 && geteuid() == getuid());
    REQUIRE(prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) == 1);
    if (argc == 2) {
        char *save = NULL;
        char *item = strtok_r(argv[1], ",", &save);
        for (size_t i = 0; i < COUNT; ++i) {
            REQUIRE(item != NULL);
            char *end;
            uintmax_t outer = strtoumax(item, &end, 10);
            REQUIRE(!*end && outer && namespace_id(i) != outer);
            item = strtok_r(NULL, ",", &save);
        }
        REQUIRE(item == NULL);
        REQUIRE(access("/run/dbus/system_bus_socket", F_OK) == -1 && errno == ENOENT);
        REQUIRE(access("/etc/passwd", F_OK) == -1 && errno == ENOENT);
        REQUIRE(prctl(PR_GET_SECCOMP, 0, 0, 0, 0) == 2);
        errno = 0;
        REQUIRE(syscall(SYS_getppid) == -1 && errno == EPERM);
        puts("OPENFLIP_BWRAP_OK");
        return 0;
    }
    REQUIRE(argc == 1);
    REQUIRE(access("/run/dbus/system_bus_socket", F_OK) == 0);
    REQUIRE(access("/etc/passwd", F_OK) == 0);
    REQUIRE(syscall(SYS_getppid) > 0);
    char ids[COUNT * 24] = {0};
    size_t offset = 0;
    for (size_t i = 0; i < COUNT; ++i) {
        int n = snprintf(ids + offset, sizeof(ids) - offset, "%s%ju",
                         i ? "," : "", namespace_id(i));
        REQUIRE(n > 0 && (size_t)n < sizeof(ids) - offset);
        offset += n;
    }
    int fd = memfd_create("openflip-filter", 0);
    REQUIRE(fd >= 3);
    scmp_filter_ctx filter = seccomp_init(SCMP_ACT_ALLOW);
    REQUIRE(filter != NULL);
    REQUIRE(seccomp_rule_add(filter, SCMP_ACT_ERRNO(EPERM), SCMP_SYS(getppid), 0) == 0);
    REQUIRE(seccomp_export_bpf(filter, fd) == 0);
    seccomp_release(filter);
    REQUIRE(lseek(fd, 0, SEEK_SET) == 0);
    char number[16];
    snprintf(number, sizeof(number), "%d", fd);
    execl("/usr/bin/bwrap", "bwrap", "--die-with-parent", "--unshare-user",
          "--unshare-pid", "--unshare-ipc", "--unshare-uts", "--unshare-net",
          "--ro-bind", "/usr", "/usr", "--symlink", "usr/bin", "/bin",
          "--symlink", "usr/lib", "/lib", "--dev", "/dev", "--proc", "/proc",
          "--tmpfs", "/tmp", "--dir", "/run", "--seccomp", number, "--",
          "/usr/bin/openflip-bwrap-test", ids, (char *)NULL);
    perror("bwrap");
    return 1;
}
