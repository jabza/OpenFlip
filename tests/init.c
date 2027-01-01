/* Tiny QEMU initramfs probe. No block devices or external userspace required. */
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

int main(void)
{
    struct utsname info;
    if (getpid() != 1 || uname(&info) || strcmp(info.machine, "armv7l"))
        return 1;
    if (mkdir("/proc", 0555) || mount("proc", "/proc", "proc", 0, NULL))
        return 1;
    long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    printf("OpenFlip early boot: Linux %s, %s, %ld CPUs\n",
           info.release, info.machine, cpus);
    if (cpus == 2)
        puts("OPENFLIP_EARLY_OK");
    fflush(stdout);
    return reboot(RB_POWER_OFF);
}
