"""openflip-speed on this computer: the numbers it prints, and its screen test
against a made-up screen. The numbers mean nothing here.

    python3 -B tests/speed.py

Needs gcc and the headers of the kernel."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
# A screen like the phone's. It keeps every picture's first line, and refuses
# what the phone's driver would refuse.
SCREEN = r"""
#define _GNU_SOURCE
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
static int memory = -1, lit, pictures;
int __real_open(const char *, int, ...);
int __wrap_open(const char *path, int flags, ...)
{
    if (!strcmp(path, "/dev/dri/card0")) return __real_open("/dev/null", flags);
    if (!strcmp(path, "/dev/dri/card1")) return memory = memfd_create("screen", 0);
    return __real_open(path, flags);
}
int __wrap_ioctl(int fd, unsigned long request, ...)
{
    va_list args;
    va_start(args, request);
    void *p = va_arg(args, void *);
    va_end(args);
    if (fd != memory) return errno = ENOTTY, -1;
    if (request == DRM_IOCTL_MODE_GETRESOURCES) {
        struct drm_mode_card_res *r = p;
        *(unsigned *)(unsigned long)r->connector_id_ptr = 31;
        *(unsigned *)(unsigned long)r->crtc_id_ptr = 41;
        r->count_connectors = r->count_crtcs = 1;
    } else if (request == DRM_IOCTL_MODE_GETCONNECTOR) {
        struct drm_mode_get_connector *c = p;
        if (c->connector_id != 31) return errno = ENOENT, -1;
        struct drm_mode_modeinfo mode = {.hdisplay = 240, .vdisplay = 320};
        *(struct drm_mode_modeinfo *)(unsigned long)c->modes_ptr = mode;
        c->count_modes = 1;
    } else if (request == DRM_IOCTL_MODE_CREATE_DUMB) {
        struct drm_mode_create_dumb *d = p;
        d->pitch = d->width * d->bpp / 8;
        d->size = (unsigned long)d->pitch * d->height;
        d->handle = 5;
        return ftruncate(fd, (long)d->size);
    } else if (request == DRM_IOCTL_MODE_ADDFB) {
        struct drm_mode_fb_cmd *f = p;
        if (f->handle != 5 || f->depth != 16 || f->pitch != 480) return errno = EINVAL, -1;
        f->fb_id = 51;
    } else if (request == DRM_IOCTL_MODE_MAP_DUMB) {
        ((struct drm_mode_map_dumb *)p)->offset = 0;
    } else if (request == DRM_IOCTL_MODE_SETCRTC) {
        struct drm_mode_crtc *c = p;
        if (c->crtc_id != 41 || c->fb_id != 51 || !c->mode_valid || c->count_connectors != 1 ||
            *(unsigned *)(unsigned long)c->set_connectors_ptr != 31) return errno = EINVAL, -1;
        lit = 1;
    } else if (request == DRM_IOCTL_MODE_DIRTYFB) {
        if (!lit || ((struct drm_mode_fb_dirty_cmd *)p)->fb_id != 51) return errno = EINVAL, -1;
        usleep(2000);
        if (++pictures == 1) {
            FILE *f = fopen("picture", "wb");
            static char all[240 * 320 * 2];
            if (!f || pread(fd, all, sizeof all, 0) != sizeof all || fwrite(all, 1, sizeof all, f) != sizeof all) return -1;
            fclose(f);
        }
    } else return errno = EINVAL, -1;
    return 0;
}
"""


class Speed(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory(prefix="openflip-speed-")
        cls.addClassCleanup(temp.cleanup)
        cls.out = Path(temp.name)
        (cls.out / "screen.c").write_text(SCREEN)
        subprocess.run(["gcc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O2", "-g", "-fsanitize=address,undefined",
                        ROOT / "native/probe/speed.c", cls.out / "screen.c", "-Wl,--wrap=open,--wrap=ioctl",
                        "-o", cls.out / "speed"], check=True)
        (cls.out / "large").write_bytes(bytes(3 << 20))

    def run_it(self, *args):
        p = subprocess.run([self.out / "speed", *args], cwd=self.out, capture_output=True, text=True, timeout=60)
        self.assertEqual((p.returncode, p.stderr), (0, ""), p.stdout)
        return p.stdout

    def test_numbers(self):
        out = self.run_it("large")
        for line in (r"measured +\d+ MHz", r"memory copy +\d+ MiB/s", r"memory, one random read +\d+ ns",
                     r"swap ", r"swappiness +\d+", r"storage, in a row +[\d.]+ MiB/s"):
            self.assertRegex(out, line)

    def test_screen(self):
        out = self.run_it("screen", "0.05")
        steps = re.findall(r"light (\d+) +asked for (\d+) MHz.*: ([\d.]+) ms a picture", out)
        self.assertEqual([(a, b) for a, b, _ in steps],
                         [(light, mhz) for light in ("10", "14") for mhz in ("25", "33", "40", "50")])
        self.assertTrue(all(2 <= float(ms) < 20 for _, _, ms in steps), out)
        self.assertEqual(out.count("NOT SET"), 8)     # there is no such screen driver here
        picture = (self.out / "picture").read_bytes()
        row = picture[100 * 480:101 * 480]
        self.assertEqual(row, b"\0\0\xff\xff" * 120)  # fine checks
        self.assertEqual(picture[-2:], b"\xff\xff")   # the brightest grey


if __name__ == "__main__":
    unittest.main()
