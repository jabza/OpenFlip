"""Run the kernel's battery percentage model on a PC. python3 -B tests/battery-model.py

The model is the real openflip-gauge.h, taken out of the kernel patch that adds
it. The cell around it is simulated: the voltage table from the board
description, an assumed resistance and made-up loads. This proves the rules,
not the accuracy on a real battery.
"""
from pathlib import Path
import random
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
PATCHES = ROOT / "board/nokia-beatles/handset/patches"
HEADER = "drivers/power/supply/openflip-gauge.h"
# /battery in the pinned board description: microvolts and percent, at rest.
TABLE = ((4380000, 100), (4292000, 95), (4234000, 90), (4190000, 85), (4158000, 80), (4125000, 75),
         (4090000, 70), (4040000, 65), (3988000, 60), (3950000, 55), (3925000, 50), (3880000, 45),
         (3840000, 40), (3800000, 35), (3784000, 30), (3761000, 25), (3743000, 20), (3722000, 16),
         (3702000, 13), (3690000, 11), (3688000, 10), (3687000, 9), (3685000, 8), (3683000, 7),
         (3677000, 6), (3656000, 5), (3612000, 4), (3554000, 3), (3462000, 2), (3322000, 1), (3000000, 0))
EMPTY = 3400000
MAH = 1500
UPDATE = 53.5
DRAIN, CHARGE, FULL = range(3)
PROGRAM = r"""
#include <stdio.h>
#include "openflip-gauge.h"
static const int table[][2] = { TABLE };
enum { ROWS = sizeof(table) / sizeof(table[0]) };
/* As power_supply_ocv2cap_simple(): a straight line between two rows, rounded. */
static int openflip_gauge_percent(const void *battery, int uv)
{
    int i = 0;
    (void)battery;
    while (i < ROWS && uv <= table[i][0]) i++;
    if (!i) return table[0][1];
    if (i == ROWS) return table[ROWS - 1][1];
    int dx = table[i - 1][0] - table[i][0], dy = table[i - 1][1] - table[i][1];
    return table[i][1] + (dy * (uv - table[i][0]) + dx / 2) / dx;
}
int main(void)
{
    struct openflip_gauge g = { .percent = -1 };
    long long a, b, c, now;
    char what;
    while (scanf(" %c %lld %lld %lld %lld", &what, &a, &b, &c, &now) == 5) {
        if (what == 'b') openflip_gauge_boot(&g, (int)a, (int)b, (int)c, (unsigned long long)now);
        else if (what == 'z') openflip_gauge_slept(&g, (unsigned long long)now);
        else openflip_gauge_sample(&g, 0, (int)a, 3400000, (enum openflip_gauge_power)b, (int)c,
                                   (unsigned long long)now);
        printf("%d\n", g.percent);
        fflush(stdout);
    }
    return 0;
}
"""


def added_file(name):
    """A file that one of the patches creates."""
    for patch in sorted(PATCHES.glob("[0-9]*.patch")):
        lines = patch.read_text().splitlines()
        if f"+++ b/{name}" in lines:
            body = []
            for line in lines[lines.index(f"+++ b/{name}") + 2:]:
                if not line.startswith("+"):
                    break
                body.append(line[1:])
            return "\n".join(body) + "\n"
    raise SystemExit(f"No patch adds {name}")


def rest_voltage(percent):
    """The table the other way round."""
    for (high, above), (low, below) in zip(TABLE, TABLE[1:]):
        if percent >= below:
            return low + (high - low) * (min(percent, 100) - below) / (above - below)
    return TABLE[-1][0]


class Phone:
    """A cell, a charger and the gauge. Times in seconds, currents in mA."""

    def __init__(self, exe, percent, ohm=0.17, mah=MAH):
        self.gauge = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.true, self.ohm, self.mah, self.now, self.shown = percent, ohm, mah, 0.0, None
        self.noise = random.Random(1)

    def close(self):
        self.gauge.stdin.close()
        self.gauge.wait()
        self.gauge.stdout.close()

    def send(self, what, a=0, b=0, c=0):
        self.gauge.stdin.write(f"{what} {a} {b} {c} {int(self.now * 1000)}\n")
        self.gauge.stdin.flush()
        self.shown = int(self.gauge.stdout.readline())
        return self.shown

    def boot(self, ocv=None, stored=-1, warm=0):
        return self.send("b", round(self.true) if ocv is None else ocv, stored, warm)

    def flow(self, load, seconds):
        self.now += seconds
        self.true = max(0, min(100, self.true - load * seconds / 36 / self.mah))

    def volts(self, load):
        return int(rest_voltage(self.true) - load * self.ohm * 1000 + self.noise.uniform(-2000, 2000))

    def awake(self, load, seconds, power=DRAIN):
        seen = []
        for _ in range(int(seconds / UPDATE)):
            self.flow(load, UPDATE)
            seen.append(self.send("s", self.volts(load), power))
            if not self.shown and power == DRAIN:
                break  # switch off
        return seen

    def sleep(self, load, seconds, ocv=True):
        self.flow(load, seconds)
        self.send("z")
        if ocv:
            self.send("s", self.volts(load), DRAIN, 1)
        return self.shown


class BatteryModel(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        build = tempfile.TemporaryDirectory()
        cls.addClassCleanup(build.cleanup)
        cls.exe = Path(build.name) / "gauge"
        (Path(build.name) / "openflip-gauge.h").write_text(added_file(HEADER))
        table = "-DTABLE=" + ",".join(f"{{{uv},{percent}}}" for uv, percent in TABLE)
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined",
                        "-fno-sanitize-recover", table, "-I", build.name, "-x", "c", "-", "-o", cls.exe],
                       input=PROGRAM, text=True, check=True)

    def phone(self, *args, **kwargs):
        phone = Phone(self.exe, *args, **kwargs)
        self.addCleanup(phone.close)
        return phone

    def calm(self, seen, direction, largest=1):
        for before, after in zip(seen, seen[1:]):
            self.assertGreaterEqual((after - before) * direction, 0)
            self.assertLessEqual(abs(after - before), largest)

    def test_whole_discharge(self):
        cells = ((0.05, 1500), (0.10, 1500), (0.17, 1500), (0.25, 1500), (0.25, 1100), (0.35, 900))
        for ohm, mah in cells:
            for loads in ((90, 180, 300, 450), (60,), (300,), (500,), (100, 600)):
                with self.subTest(ohm=ohm, mah=mah, loads=loads):
                    phone, pick, seen = self.phone(100, ohm, mah), random.Random(7), []
                    phone.boot()
                    while phone.shown:
                        seen += phone.awake(pick.choice(loads), 600)
                        if phone.shown:
                            self.assertGreaterEqual(phone.shown - phone.true, -10)
                            self.assertLessEqual(phone.shown - phone.true, 16)
                    # Zero comes from the voltage and may cut the last few percent short.
                    last = [value for value in seen if value]
                    self.calm(last, -1)
                    self.assertLessEqual(last[-1], 12)
                    # Still enough voltage to save everything and switch off.
                    self.assertGreater(phone.volts(450), 3200000)

    def test_light_to_heavy_load(self):
        phone = self.phone(60)
        phone.boot()
        before = phone.awake(60, 1800)[-1]
        during = phone.awake(650, 300)
        self.assertLessEqual(before - during[-1], 3)
        # The voltage jumps back. The percentage doesn't.
        after = phone.awake(60, 1800)
        self.calm([before, *during, *after], -1)

    def test_sleep(self):
        phone = self.phone(90)
        phone.boot()
        phone.awake(200, 600)
        phone.sleep(40, 8 * 3600)
        self.assertLessEqual(abs(phone.shown - phone.true), 4)
        # Without a resting voltage the first good reading does the same.
        phone.sleep(40, 8 * 3600, ocv=False)
        phone.awake(150, 120)
        self.assertLessEqual(abs(phone.shown - phone.true), 8)

    def test_short_sleeps(self):
        phone, seen = self.phone(50), []
        phone.boot()
        for _ in range(200):
            seen += [phone.sleep(30, 240), *phone.awake(250, 60)]
        self.calm(seen, -1, 3)
        self.assertLessEqual(abs(phone.shown - phone.true), 6)

    def test_stale_resting_voltage(self):
        phone = self.phone(95)
        phone.boot()
        phone.now += 5
        phone.send("z")
        # A few seconds of sleep: the register can hold last week's value.
        self.assertEqual(phone.send("s", 3390000, DRAIN, 1), 95)
        phone.awake(150, 300)
        self.assertGreaterEqual(phone.shown, 92)

    def test_charge(self):
        phone = self.phone(20)
        phone.boot()
        phone.awake(200, 600)
        seen = [phone.shown]
        while phone.true < 99.5:
            into = 440 if phone.true < 85 else 440 * (101 - phone.true) / 16
            seen += phone.awake(-into, 600, CHARGE)
            self.assertLessEqual(abs(phone.shown - phone.true), 15)
        self.calm(seen, 1)
        self.assertLessEqual(seen[-1], 99)
        self.assertEqual(phone.awake(-5, 60, FULL)[-1], 100)
        # Overnight on the cable, then off it.
        self.assertEqual(phone.awake(10, 4 * 3600, FULL)[-1], 100)
        self.calm([100, *phone.awake(200, 3600)], -1)
        self.assertLessEqual(abs(phone.shown - phone.true), 8)

    def test_done_but_empty(self):
        """A charger that says done for ever must not hide a cell that runs down."""
        phone = self.phone(99)
        phone.boot()
        phone.awake(200, 7 * 3600, FULL)
        self.assertLess(phone.shown, 30)

    def test_cable_in_and_out(self):
        phone, seen = self.phone(50), []
        phone.boot()
        for _ in range(20):
            seen += phone.awake(-400, 120, CHARGE) + phone.awake(200, 120)
        self.assertLessEqual(max(seen) - min(seen), 3)

    def test_heavy_use_on_the_charger(self):
        phone = self.phone(50)
        phone.boot()
        phone.awake(300, 3 * 3600, CHARGE)
        self.assertLessEqual(phone.shown, 50)

    def test_empty(self):
        phone = self.phone(6)
        phone.boot()
        phone.awake(150, 300)
        # One dip isn't empty. Two in a row are.
        high = phone.volts(150)
        phone.now += UPDATE
        self.assertGreater(phone.send("s", 3380000, DRAIN), 0)
        for _ in range(4):
            phone.now += UPDATE
            self.assertGreater(phone.send("s", high, DRAIN), 0)
        for _ in range(5):
            phone.now += UPDATE
            phone.send("s", 3390000, DRAIN)
        self.assertEqual(phone.shown, 0)
        # It stays empty without a charger and comes back with one.
        self.assertEqual(phone.awake(20, 600)[-1], 0)
        self.assertGreater(phone.awake(-450, 600, CHARGE)[-1], 0)

    def test_boot(self):
        for ocv, stored, warm, shown in (
                (60, 58, 0, 58), (60, 30, 0, 60), (60, 90, 0, 60), (60, -1, 0, 60),
                (80, 52, 1, 52), (-1, 44, 0, 44), (-1, -1, 0, -1), (60, 127, 0, 60), (60, 126, 1, 60)):
            with self.subTest(ocv=ocv, stored=stored, warm=warm):
                self.assertEqual(self.phone(60).boot(ocv, stored, warm), shown)

    def test_wrong_start_is_mended_once(self):
        low = self.phone(70)
        low.boot(30)
        self.assertGreaterEqual(low.awake(150, 60)[0], 60)
        high = self.phone(40)
        high.boot(95)
        self.assertLessEqual(high.awake(-400, 60, CHARGE)[0], 60)
        unknown = self.phone(40)
        unknown.boot(-1)
        self.assertLessEqual(abs(unknown.awake(200, 60)[0] - 40), 12)


if __name__ == "__main__":
    unittest.main()
