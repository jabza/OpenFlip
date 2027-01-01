/* Early init for the emulator update test. It mounts a slot the way the phone
 * does: slot_root() for the checked root, userdata on /var. */
#include "slot-root.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <termios.h>
#include <unistd.h>

static _Noreturn void stop(const char *what, int error)
{
    printf("OPENFLIP_UPDATE_INIT_FAIL %s %s\n", what, strerror(error));
    reboot(RB_AUTOBOOT);
    for (;;) pause();
}

int main(void)
{
    char root[32], device[16];
    if (getpid() != 1) return 2;
    if (mount("devtmpfs", "/dev", "devtmpfs", 0, NULL) || mount("proc", "/proc", "proc", 0, NULL) ||
        mount("sysfs", "/sys", "sysfs", 0, NULL))
        return 1;
    int console = open("/dev/console", O_RDWR);
    for (int i = 0; i < 3; ++i) dup2(console, i);
    setvbuf(stdout, NULL, _IONBF, 0);
#ifdef PANIC
    puts("OPENFLIP_UPDATE_PANIC");
    tcdrain(STDOUT_FILENO);   /* or the panic can come before the line is out */
    return 1;   /* the kernel panics and restarts */
#endif
    int rc = slot_root(root);
    if (rc) stop("slot", -rc);
    if (mount(root, "/root", "squashfs", MS_RDONLY, NULL)) stop("root", errno);
    if (slot_partition("userdata", 2621440, 5013471, device)) stop("userdata", ENODEV);
    unsigned major, minor;
    sscanf(device, "%u:%u", &major, &minor);
    if (mknod("/dev/userdata", S_IFBLK | 0600, makedev(major, minor)) || mount("/dev/userdata", "/root/var", "ext4",
                                                                             MS_NOSUID | MS_NODEV, NULL))
        stop("var", errno);
    if (mount("/dev", "/root/dev", NULL, MS_MOVE, NULL) || mount("/proc", "/root/proc", NULL, MS_MOVE, NULL) ||
        mount("/sys", "/root/sys", NULL, MS_MOVE, NULL) || chdir("/root") ||
        mount(".", "/", NULL, MS_MOVE, NULL) || chroot(".") || chdir("/"))
        stop("switch", errno);
    printf("OPENFLIP_UPDATE_ROOT %s\n", root);
    execl("/usr/lib/systemd/systemd", "systemd", (char *)NULL);
    stop("systemd", errno);
}
