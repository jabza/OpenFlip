"""Offline tests of the USB-disconnected voltage screen's sampling guards.

Use VADC_CC and VADC_RUN to repeat the same tests under qemu-arm.
"""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
# The QEMU virt guest has no Nokia framebuffer. Exercise the real activation
# code with a simulated fb0, without mounting anything or running PID 1.
PANEL = r"""
#define main probe_init
#include "probe/init.c"
#undef main
#include <assert.h>
#include <stdarg.h>

static int width = 240, bpp = 16, activations, closed;
static bool fail;
int __wrap_open(const char *path, int flags, ...)
{
    assert(!strcmp(path, "/dev/fb0"));
    assert(flags == (O_RDWR | O_CLOEXEC | O_NOFOLLOW));
    return 42;
}
int __wrap_close(int fd) { assert(fd == 42); ++closed; return 0; }
int __wrap_ioctl(int fd, unsigned long request, ...)
{
    assert(fd == 42);
    va_list args;
    va_start(args, request);
    int result = 0;
    if (request == FBIOGET_VSCREENINFO) {
        struct fb_var_screeninfo *v = va_arg(args, struct fb_var_screeninfo *);
        *v = (struct fb_var_screeninfo){.xres=width, .yres=320, .bits_per_pixel=bpp};
    } else {
        assert(request == FBIOBLANK && va_arg(args, int) == FB_BLANK_UNBLANK);
        ++activations;
        if (fail) result = -1;
    }
    va_end(args);
    return result;
}
// ARM glibc with 64-bit file offsets and time redirects both calls.
extern __typeof__(__wrap_open) __wrap_open64 __attribute__((alias("__wrap_open")));
extern __typeof__(__wrap_ioctl) __wrap___ioctl_time64 __attribute__((alias("__wrap_ioctl")));
int main(void)
{
    assert(activate_inner_panel() && activations == 1);
    bpp = 32;
    assert(activate_inner_panel() && activations == 2);
    width = 320;
    assert(!activate_inner_panel() && activations == 2);
    width = 240;
    bpp = 8;
    assert(!activate_inner_panel() && activations == 2);
    bpp = 16;
    fail = true;
    assert(!activate_inner_panel() && activations == 3 && closed == 5);

    // The frozen frame must carry the immediately preceding pair, not the
    // first ADC reading of the session. Only the first changed pair is drawn.
    struct voltage_capture capture = {.start = 100, .deadline = 220};
    struct power_snapshot s = {.voltage_uv = 4272000, .ocv_uv = 4272000, .limit_uv = 4375000};
    char detail[128];
    const char *initial = "OPENFLIP_VADC 4272000 39200 31130 37495";
    const char *previous = "OPENFLIP_VADC 4272000 39297 31122 37496";
    const char *updated = "OPENFLIP_VADC 4290000 39298 31121 37496";
    assert(capture_pair(&capture, 100, initial, &s, detail));
    assert(!strcmp(detail, "initial 4272000 4375000 0"));
    assert(capture_pair(&capture, 165, previous, &s, detail));
    assert(!capture.held && capture.deadline == 220);
    s.voltage_uv = 4290000;
    assert(capture_pair(&capture, 166, updated, &s, detail));
    assert(!strcmp(detail, "changed 4272000 4375000 66 OPENFLIP_VADC 4272000 39297 31122 37496"));
    assert(capture.held && capture.deadline == 181);
    s.voltage_uv = 4272000;
    assert(!capture_pair(&capture, 167, initial, &s, detail));
    assert(capture.deadline == 181);
}
"""


class VoltagePanel(unittest.TestCase):
    def test_inner_panel_activation(self):
        with tempfile.TemporaryDirectory() as t:
            exe = Path(t) / 'panel'
            subprocess.run([os.getenv('VADC_CC', 'cc'), '-std=c11', '-Wall', '-Wextra', '-Werror',
                            '-Os', '-static', '-Inative', '-DOPENFLIP_VADC_SCREEN', '-DOPENFLIP_VADC',
                            '-DOPENFLIP_PARITY', 'native/power.c', 'native/probe/voltage.c',
                            '-Wl,--wrap=open,--wrap=open64,--wrap=close,--wrap=ioctl,--wrap=__ioctl_time64',
                            '-x', 'c', '-', '-o', exe],
                           input=PANEL, text=True, check=True, cwd=ROOT)
            subprocess.run([*shlex.split(os.getenv('VADC_RUN', '')), exe], check=True, cwd=t, timeout=10)


# Exercise the real sysfs reader for both samples. A linker wrapper simulates a
# change at the second read without racing a background writer against QEMU.
HARNESS = r"""
#include "power.h"
#include "probe/voltage.h"
#include <stdio.h>
#include <string.h>

static const char *change;
static unsigned reads;
struct power_snapshot __real_power_read(void);

struct power_snapshot __wrap_power_read(void)
{
    struct power_snapshot s = __real_power_read();
    if (++reads == 2) {
        if (!strcmp(change, "change")) s.voltage_uv += 300;
        if (!strcmp(change, "high")) s.voltage_uv = 4455600;
        if (!strcmp(change, "online")) s.usb_online = 1;
        if (!strcmp(change, "unknown")) s.usb_online = POWER_UNKNOWN;
        if (!strcmp(change, "absent")) s.present = 0;
    }
    return s;
}

int main(int argc, char **argv)
{
    char line[64] = "stale result";
    change = argc == 2 ? argv[1] : "";
    struct power_snapshot sample;
    int status = voltage_record(line, &sample);
    if (!status && (sample.voltage_uv != 4320000 || sample.usb_online ||
                    sample.ocv_uv != 4319700 || sample.limit_uv != 4375000)) return 98;
    if (!memchr(line, 0, sizeof line) || (!status && reads < 2)) return 99;
    fputs(line, stdout);
    return status;
}
"""


class VoltageScreen(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        build = tempfile.TemporaryDirectory()
        cls.addClassCleanup(build.cleanup)
        cls.exe = Path(build.name) / 'voltage-record'
        subprocess.run([os.getenv('VADC_CC', 'cc'), '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-Os', '-static', '-Inative', '-DOPENFLIP_VADC_SCREEN',
                        '-DPOWER_SUPPLY_ROOT="."', '-DVADC_ROOT="."', '-Wl,--wrap=power_read',
                        'native/power.c', 'native/probe/voltage.c', '-x', 'c', '-', '-o', cls.exe],
                       input=HARNESS, text=True, check=True, cwd=ROOT)

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.battery = self.root / 'pm8916-bms-vm'
        self.usb = self.root / 'pm8916-lbc-chgr'
        self.adc = self.root / 'iio:device3'
        for folder in (self.battery, self.usb, self.adc):
            folder.mkdir()
        (self.battery / 'type').write_text('Battery\n')
        (self.battery / 'present').write_text('1\n')
        (self.battery / 'voltage_now').write_text('4320000\n')
        (self.battery / 'voltage_ocv').write_text('4319700\n')
        (self.usb / 'constant_charge_voltage_max').write_text('4375000\n')
        (self.usb / 'type').write_text('USB\n')
        (self.usb / 'online').write_text('0\n')
        for n, label in [(6, 'VBAT_SNS'), (9, 'REF_625MV'), (10, 'REF_1250MV'),
                         (14, 'GND_REF'), (15, 'VDD_VADC')]:
            (self.adc / f'in_voltage{n}_label').write_text(label + '\n')
        for n, value in [(9, 30976), (10, 37376), (6, 38976)]:
            (self.adc / f'in_voltage{n}_raw').write_text(f'{value}\n')

    def check(self, code, change='', raw=38976):
        result = subprocess.run([*shlex.split(os.getenv('VADC_RUN', '')), self.exe, change],
                                capture_output=True, cwd=self.root, timeout=10)
        self.assertEqual(result.returncode, code, result.stderr)
        self.assertEqual(result.stdout,
                         f'OPENFLIP_VADC 4320000 {raw} 30976 37376'.encode() if not code else b'')

    def test_disconnected(self):
        self.check(0)
        # A PM8916 can omit the presence flag even with a valid reading.
        (self.battery / 'present').unlink()
        self.check(0)

    def test_usb_active_missing_or_invalid(self):
        online = self.usb / 'online'
        online.write_text('1\n')
        self.check(3)
        online.unlink()
        self.check(4)
        online.write_text('2\n')
        self.check(4)
        shutil.rmtree(self.usb)
        self.check(4)

    def test_absent_or_missing_battery(self):
        (self.battery / 'voltage_now').unlink()
        self.check(5)
        (self.battery / 'voltage_now').write_text('4320000\n')
        (self.battery / 'present').write_text('0\n')
        self.check(5)
        shutil.rmtree(self.battery)
        self.check(5)

    def test_bms_design_limits(self):
        for uv in (3399900, 4400100, 4455600):
            with self.subTest(uv=uv):
                (self.battery / 'voltage_now').write_text(f'{uv}\n')
                self.check(2)

    def test_direct_limits_before_rounding(self):
        # With these references the boundary lies between adjacent ADC codes.
        for raw in (34000, 36181, 36182, 39594, 39595, 39800):
            with self.subTest(raw=raw):
                (self.adc / 'in_voltage6_raw').write_text(f'{raw}\n')
                self.check(0 if 36182 <= raw <= 39594 else 2, raw=raw)

    def test_invalid_adc(self):
        for data in ('24576\n', '43008\n', 'x0000\n', '38976\0\n', '38976'):
            with self.subTest(data=data):
                (self.adc / 'in_voltage6_raw').write_text(data)
                self.check(1)
        (self.adc / 'in_voltage6_raw').write_text('38976\n')
        (self.adc / 'in_voltage9_raw').write_text('37376\n')
        self.check(1)
        (self.adc / 'in_voltage9_raw').write_text('30976\n')
        (self.adc / 'in_voltage15_label').unlink()
        self.check(1)
        shutil.rmtree(self.adc)
        self.check(1)

    def test_change_during_sample(self):
        for change, code in [('change', 6), ('high', 2), ('online', 3), ('unknown', 4), ('absent', 5)]:
            with self.subTest(change=change):
                self.check(code, change)


if __name__ == '__main__':
    unittest.main()
