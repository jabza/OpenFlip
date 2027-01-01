/* RAM probe only. PID 1 owns ttyGS0 and writes the test result separately.
 * Usage: openflip-serial [--dry-run]. No arguments configure one ACM port.
 */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>

#define CONFIG_ROOT "/sys/kernel/config"
#define CONFIGFS_MAGIC 0x62656570 /* Linux fs/configfs/mount.c */
#define GADGET CONFIG_ROOT "/usb_gadget/openflip"
#define ACM "functions/acm.usb0"
#define LINK "configs/c.1/acm.usb0"

static int attribute(const char *path, const char *value)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    size_t len = strlen(value);
    ssize_t n = write(fd, value, len);
    if (n != (ssize_t)len) {
        int error = n < 0 ? errno : EIO;
        close(fd);
        errno = error;
        return -1;
    }
    return close(fd);
}

static int first_udc(char name[256])
{
    DIR *dir = opendir("/sys/class/udc");
    if (!dir)
        return -1;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        if (entry->d_name[0] == '.')
            continue;
        snprintf(name, 256, "%s", entry->d_name);
        closedir(dir);
        return 0;
    }
    closedir(dir);
    errno = ENODEV;
    return -1;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--dry-run")) {
        puts("Plan only: require nokia,beatles, find first UDC, mount configfs if needed.");
        puts("Create OpenFlip RAM test (1d6b:0104), ACM ttyGS0 only, then bind UDC.");
        puts("No serial number, storage, network, HID or login.");
        return 0;
    }
    if (argc != 1) {
        fputs("Usage: openflip-serial [--dry-run]\n", stderr);
        return 2;
    }

    /* Require the first compatible, including its NUL. A shared SoC is insufficient. */
    static const char board[] = "nokia,beatles";
    char id[sizeof board];
    int fd = open("/proc/device-tree/compatible", O_RDONLY | O_CLOEXEC);
    if (fd < 0 || read(fd, id, sizeof id) != (ssize_t)sizeof id ||
        memcmp(id, board, sizeof id)) {
        fputs("OpenFlip serial: missing or incompatible device tree\n", stderr);
        return 1;
    }
    close(fd);

    char udc[256];
    if (first_udc(udc)) {
        perror("OpenFlip serial: no USB device controller");
        return 1;
    }
    struct statfs fs;
    if (statfs(CONFIG_ROOT, &fs) ||
        (fs.f_type != CONFIGFS_MAGIC &&
         mount("configfs", CONFIG_ROOT, "configfs", MS_NODEV | MS_NOSUID | MS_NOEXEC, NULL))) {
        perror("OpenFlip serial: configfs");
        return 1;
    }
    /* Never modify an existing gadget or detach an occupied controller. */
    if (mkdir(GADGET, 0700) || chdir(GADGET)) {
        perror("OpenFlip serial: create gadget");
        return 1;
    }
    /* Linux test identity from drivers/usb/gadget/legacy/multi.c. */
    if (attribute("idVendor", "0x1d6b") || attribute("idProduct", "0x0104") ||
        attribute("bDeviceClass", "0x02") || mkdir("strings/0x409", 0700) ||
        attribute("strings/0x409/manufacturer", "OpenFlip") ||
        attribute("strings/0x409/product", "OpenFlip RAM test") ||
        mkdir("configs/c.1", 0700) || mkdir(ACM, 0700))
        goto failed;

    /* Another function may own ttyGS0. Refuse to publish the wrong port. */
    fd = open(ACM "/port_num", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        goto failed;
    char port[2];
    ssize_t n = read(fd, port, sizeof port);
    close(fd);
    if (n != 2 || memcmp(port, "0\n", 2)) {
        errno = EBUSY;
        goto failed;
    }
    if (symlink(GADGET "/" ACM, LINK) || attribute("UDC", udc))
        goto failed;
    return 0;

failed:
    perror("OpenFlip serial: ACM setup");
    unlink(LINK);
    rmdir(ACM);
    rmdir("configs/c.1");
    rmdir("strings/0x409");
    rmdir(GADGET);
    return 1;
}
