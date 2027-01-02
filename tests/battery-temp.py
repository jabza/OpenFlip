"""Run the kernel's battery temperature on a PC. python3 -B tests/battery-temp.py [KERNEL]

The real openflip-battery-temp.h, taken out of the kernel patch that adds it.
With a patched kernel tree (default WORK/handset/linux) also the real functions
of pm8916_lbc.c that write the limits, on registers that are only numbers here.
The chip's comparator stops the charger by itself. These are the softer limits
before that, and the number that the phone shows.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
PATCHES = ROOT / "board/nokia-beatles/handset/patches"
HEADER = "drivers/power/supply/openflip-battery-temp.h"
WORK = Path(os.environ.get("WORK", Path.home() / ".cache/openflip"))
KERNEL = Path(sys.argv.pop(1)) if len(sys.argv) > 1 else WORK / "handset/linux"
OVERLAY = ROOT / "board/nokia-beatles/handset/dt/10-power.dtso"
GND, VDD = 24576, 40960
NONE = -1000
COLD, COOL, NORMAL, WARM, HOT = range(5)
PROGRAM = r"""
#include <stdio.h>
#include "openflip-battery-temp.h"
int main(void)
{
    enum openflip_batt_zone zone = OF_BATT_NORMAL;
    const int limit[] = { 10, 150, 450, 550 };
    int a, b, c;
    char what;
    while (scanf(" %c %d %d %d", &what, &a, &b, &c) == 4)
        printf("%d\n", what == 't' ? openflip_batt_deci_c(a, b, c) : (int)(zone = openflip_batt_zone(zone, a, limit)));
}
"""

# As little of Linux as those functions need.
STAND_IN = r"""
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint32_t u32; typedef int32_t s32;
#define BIT(n) (1u << (n))
#define GENMASK(h, l) (((2u << (h)) - 1) & ~((1u << (l)) - 1))
#define HZ 100
#define clamp_t(t, v, lo, hi) ((t)(v) < (t)(lo) ? (t)(lo) : (t)(v) > (t)(hi) ? (t)(hi) : (t)(v))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof(*(a)))
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define PTR_ERR(p) ((int)(intptr_t)(p))
#define IS_ERR(p) ((intptr_t)(p) < 0 && (intptr_t)(p) > -4096)
#define EPROBE_DEFER 517
#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
#define to_delayed_work(w) container_of(w, struct delayed_work, work)
#define dev_err(d, ...) ((void)(d), fprintf(stderr, __VA_ARGS__))
#define dev_info(d, ...) ((void)(d), fprintf(stderr, __VA_ARGS__))
#define dev_err_probe(d, e, ...) ((void)(d), fprintf(stderr, __VA_ARGS__), (e))
#define lockdep_assert_held(l) ((void)(l))
#define time_before(a, b) ((long)((a) - (b)) < 0)
#define INIT_DELAYED_WORK(w, f) ((w)->f_ = (f))
#include <stddef.h>
struct device { int unused; };
struct regmap { unsigned char reg[0x2000]; };
struct mutex { int held; };
struct work_struct { int unused; };
struct delayed_work { struct work_struct work; void (*f_)(struct work_struct *); };
struct iio_channel { int code; };
enum { EXTCON_NONE, EXTCON_USB };
struct power_supply; struct extcon_dev; struct power_supply_battery_info;
enum { POWER_SUPPLY_HEALTH_UNKNOWN, POWER_SUPPLY_HEALTH_GOOD, POWER_SUPPLY_HEALTH_OVERHEAT,
       POWER_SUPPLY_HEALTH_COLD, POWER_SUPPLY_HEALTH_WARM, POWER_SUPPLY_HEALTH_COOL };
static unsigned long jiffies = 1000;
static int queued, told, system_freezable_power_efficient_wq;
static struct iio_channel adc[3];
static struct device *dev_of(void *d) { return d; }
static void mutex_lock(struct mutex *m) { if (m->held++) puts("locked twice"); }
static void mutex_unlock(struct mutex *m) { m->held--; }
static void usleep_range(int a, int b) { (void)a; (void)b; }
static int regmap_read(struct regmap *m, unsigned a, unsigned *v) { *v = m->reg[a]; return 0; }
static int regmap_write(struct regmap *m, unsigned a, unsigned v) { m->reg[a] = v; return 0; }
static int regmap_update_bits(struct regmap *m, unsigned a, unsigned mask, unsigned v)
{ m->reg[a] = (m->reg[a] & ~mask) | (v & mask); return 0; }
static int iio_read_channel_raw(struct iio_channel *c, int *v) { *v = c->code; return c->code < 0 ? -EIO : 1; }
static struct iio_channel *devm_iio_channel_get_all(struct device *d) { (void)d; return adc; }
static void queue_delayed_work(int w, struct delayed_work *d, int t) { (void)w; (void)d; (void)t; queued++; }
static void power_supply_changed(struct power_supply *p) { (void)p; told++; }
static int cancel_delayed_work_sync(struct delayed_work *d) { (void)d; return 0; }
static int device_property_read_u32(struct device *d, const char *name, u32 *v)
{
    static const struct { const char *name; u32 value; } tree[] = { TREE };
    (void)d;
    for (unsigned i = 0; i < ARRAY_SIZE(tree); i++)
        if (!strcmp(tree[i].name, name)) return *v = tree[i].value, 0;
    return -EINVAL;
}
"""
DRIVE = r"""
int main(void)
{
    static struct device device;
    static struct regmap map;
    static struct pm8916_lbc_charger chg = { .reg = { 0x1000, 0x1200, 0x1300, 0x1600 }, .online = true,
        .charge_voltage_safe = 4375000, .charge_voltage_max = 4400000,
        .charge_current_safe = 540000, .charge_current_max = 540000 };
    int level, status;
    chg.dev = dev_of(&device);
    chg.regmap = &map;
    map.reg[0x1249] = 0x62;
    adc[0].code = 24576 + 860 * 16384 / 1800; adc[1].code = 24576; adc[2].code = 40960;
    if (pm8916_lbc_charger_temp_init(&chg)) return 1;
    mutex_lock(&chg.lock);
    pm8916_lbc_charger_configure(&chg);
    mutex_unlock(&chg.lock);
    printf("%#x %#x\n", map.reg[0x1249], map.reg[0x124a]);
    while (scanf("%d %x", &level, &status) == 2) {
        adc[0].code = level < 0 ? -1 : 24576 + level * 16384 / 1800;
        map.reg[0x1209] = status;
        jiffies += 3000;
        queued = told = 0;
        if (level >= 9998) pm8916_lbc_charger_on_battery(&chg, level == 9999);
        else chg.temp_work.f_(&chg.temp_work.work);
        printf("%d %d %d %d %d %d\n", 4000000 + map.reg[0x1040] * 25000, (map.reg[0x1044] + 1) * 90000,
               map.reg[0x1049], pm8916_lbc_charger_health(&chg), queued, told);
    }
    pm8916_lbc_charger_temp_stop(&chg);
    return chg.charge_current_max != 540000 || chg.charge_voltage_max != 4375000;
}
"""
GOOD, OVERHEAT, IS_COLD, IS_WARM, IS_COOL = range(1, 6)


def header():
    text = next(t for t in (p.read_text() for p in sorted(PATCHES.glob("*.patch"))) if f"+++ b/{HEADER}" in t)
    lines = text.split(f"+++ b/{HEADER}\n", 1)[1].split("\n")[1:]
    out = []
    for line in lines:
        if not line.startswith("+"):
            break
        out.append(line[1:])
    return "\n".join(out) + "\n"


class Temperature(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        folder = tempfile.TemporaryDirectory(prefix="openflip-temp-")
        cls.addClassCleanup(folder.cleanup)
        folder = Path(folder.name)
        (folder / Path(HEADER).name).write_text(header())
        (folder / "main.c").write_text(PROGRAM)
        cls.program = folder / "temp"
        subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined",
                        "-fno-sanitize-recover=all", folder / "main.c", "-o", cls.program], check=True)
        cls.table = [tuple(map(int, row)) for row in re.findall(r"\{ (-?\d+), (\d+) \}", header())]

    def run_it(self, what, rows):
        text = "".join(f"{what} {' '.join(map(str, row))}\n" for row in rows)
        done = subprocess.run([self.program], input=text, text=True, capture_output=True, check=True)
        return [int(word) for word in done.stdout.split()]

    def temps(self, levels):
        return self.run_it("t", [(GND + round(level * (VDD - GND) / 1800), GND, VDD) for level in levels])

    def test_the_table(self):
        self.assertGreater(len(self.table), 5)
        found = self.temps([level for _, level in self.table])
        for (wanted, _), got in zip(self.table, found):
            self.assertAlmostEqual(got, wanted, delta=3)

    def test_hotter_is_hotter(self):
        found = self.temps(range(30, 1780, 5))
        self.assertEqual(found, sorted(found, reverse=True))
        self.assertEqual((found[0], found[-1]), (self.table[-1][0], self.table[0][0]))

    def test_no_thermistor_is_no_temperature(self):
        self.assertEqual(self.temps([0, 10, 1790, 1800]), [NONE] * 4)
        self.assertEqual(self.run_it("t", [(30000, GND, GND), (30000, VDD, GND), (0, 0, 0)]), [NONE] * 3)

    def test_zones_do_not_flutter(self):
        steps = ((250, NORMAL), (449, NORMAL), (450, WARM), (431, WARM), (NONE, WARM), (430, NORMAL), (449, NORMAL),
                 (550, HOT), (531, HOT), (530, WARM), (549, WARM), (560, HOT), (440, WARM), (560, HOT), (300, NORMAL),
                 (151, NORMAL), (150, COOL), (169, COOL), (170, NORMAL), (10, COLD), (29, COLD), (30, COOL), (11, COOL),
                 (-300, COLD), (650, HOT), (-300, COLD), (NONE, COLD), (200, NORMAL))
        self.assertEqual(self.run_it("z", [(t, 0, 0) for t, _ in steps]), [zone for _, zone in steps])

    def test_what_the_charger_is_told(self):
        """The warm and cool limits reach the chip and go again. Nothing ever exceeds 4.375 V and 540 mA."""
        source = KERNEL / "drivers/power/supply/pm8916_lbc.c"
        if not source.is_file() or "openflip-battery-temp.h" not in source.read_text():
            self.skipTest(f"no patched kernel in {KERNEL}")
        text = source.read_text()
        middle = text[text.index("/* Two bytes: type + subtype */"):text.index("/*\n * The charger reports the end")]
        limits = dict(re.findall(r"(qcom,[\w-]*bat[\w-]*) = <(-?\d+)>", OVERLAY.read_text()))
        self.assertEqual(len(limits), 8)
        tree = ", ".join(f'{{ "{name}", {value} }}' for name, value in limits.items())
        folder = Path(self.program).parent
        (folder / "driver.c").write_text(STAND_IN.replace("TREE", tree) + '#include "openflip-battery-temp.h"\n' + middle + DRIVE)
        subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wno-unused-function",
                        "-Wno-unused-const-variable", "-Werror", "-fsanitize=undefined,address",
                        folder / "driver.c", "-o", folder / "driver"], check=True)
        cold, cool, warm, hot = (int(limits[f"qcom,{name}-bat-decidegc"]) for name in ("cold", "cool", "warm", "overheat"))
        at = dict(enumerate(self.temps(range(100, 1700)), 100))
        level = lambda wanted: min(at, key=lambda n: abs(at[n] - wanted))
        on, off = 0xa0, 0x21
        normal = (4375000, 540000, on)
        less = lambda kind: (min(4375, int(limits[f"qcom,{kind}-bat-mv"])) * 1000 // 25000 * 25000,
                             min(540, int(limits[f"qcom,ibatmax-{kind}-ma"])) * 1000 // 90000 * 90000, on)
        fine, too_hot, too_cold = 0x80, 0xc0, 0x00      # what the comparator says
        steps = ((level(250), fine, normal, GOOD, 0), (level(warm + 10), fine, less("warm"), IS_WARM, 1),
                 (level(warm - 10), fine, less("warm"), IS_WARM, 0), (-1, fine, less("warm"), IS_WARM, 0),
                 (level(hot + 10), fine, None, OVERHEAT, 1), (level(hot - 10), fine, None, OVERHEAT, 0),
                 (level(hot - 30), too_hot, less("warm"), OVERHEAT, 1), (level(warm - 30), fine, normal, GOOD, 1),
                 (level(cool - 10), fine, less("cool"), IS_COOL, 1), (level(cold - 10), fine, None, IS_COLD, 1),
                 (level(-250), too_cold, None, IS_COLD, 0), (level(250), fine, normal, GOOD, 1))
        done = subprocess.run([folder / "driver"], text=True, capture_output=True,
                              input="".join(f"{a} {b:x}\n" for a, b, *_ in steps))
        self.assertEqual(done.returncode, 0, done.stderr)
        # From the battery with the cable in: off, still off after a look at the temperature, on again.
        orders = (9999, level(250), level(cool - 10), level(250), 9998, level(250))
        switched = subprocess.run([folder / "driver"], text=True, capture_output=True,
                                  input="".join(f"{order} {fine:x}\n" for order in orders))
        self.assertEqual([int(line.split()[2]) for line in switched.stdout.splitlines()[1:]],
                         [off] * 4 + [on] * 2, switched.stderr)
        first, *rest = done.stdout.splitlines()
        # On with the narrow limits. What else was in the register stays.
        self.assertEqual(first, "0xe1 0xc0")
        for line, (_, _, charger, health, told) in zip(rest, steps, strict=True):
            volts, amps, control, *other = map(int, line.split())
            self.assertEqual(other, [health, 1, told], (line, done.stderr))
            self.assertLessEqual(volts, 4375000)
            self.assertLessEqual(amps, 540000)
            if charger:
                self.assertEqual((volts, amps, control), charger, (line, done.stderr))
            else:
                self.assertEqual(control, off, (line, done.stderr))


if __name__ == "__main__":
    unittest.main()
