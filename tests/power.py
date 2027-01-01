"""Compile the Linux reader with synthetic supplies only. Run python3 -B tests/power.py."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
UNKNOWN = -2147483648
BATTERY = "pm8916-bms-vm"
CHARGER = "pm8916-lbc-chgr"
PROGRAM = r"""
#include "power.h"
#include <stdio.h>
#include <string.h>
int main(void)
{
    struct power_snapshot p = power_read();
    char line[POWER_REPORT_SIZE];
    int n = power_report(line, &p);
    if (n < 1 || n >= POWER_REPORT_SIZE || (int)strlen(line) != n) return 1;
    return fputs(line, stdout) < 0;
}
"""


class PowerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        build = tempfile.TemporaryDirectory()
        cls.addClassCleanup(build.cleanup)
        cls.exe = Path(build.name) / "power-check"
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Os",
                        '-DPOWER_SUPPLY_ROOT="supplies"', "-I", ROOT / "native",
                        ROOT / "native/power.c", "-x", "c", "-", "-o", cls.exe],
                       input=PROGRAM, text=True, check=True)

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def supply(self, name, **attrs):
        path = self.root / "devices" / name
        path.mkdir(parents=True, exist_ok=True)
        link = self.root / "supplies" / name
        link.parent.mkdir(exist_ok=True)
        if not link.exists():
            link.symlink_to(path)
        for attr, value in attrs.items():
            (path / attr).write_text(f"{value}\n", encoding="ascii")
        return path

    def expect(self, *fields):
        raw = subprocess.check_output([self.exe], cwd=self.root)
        expected = "OPENFLIP_POWER " + " ".join(map(str, fields)) + "\n"
        self.assertEqual(raw, expected.encode("ascii"))

    def test_missing_and_unrelated(self):
        self.expect(*([UNKNOWN] * 10))
        self.supply("other-battery", type="Battery", capacity=99)
        self.supply(BATTERY, type="USB", capacity=77)
        self.supply(CHARGER, type="Mains", online=1)
        self.expect(*([UNKNOWN] * 10))

    def test_sparse_pm8916(self):
        self.supply(BATTERY, type="Battery", voltage_now=4010000, voltage_ocv=3999000)
        self.supply(CHARGER, type="USB", online=1, constant_charge_current=450000)
        self.expect(UNKNOWN, UNKNOWN, UNKNOWN, 4010000, 3999000,
                    UNKNOWN, UNKNOWN, UNKNOWN, 1, 450000)

    def test_signed_readings_and_independent_status(self):
        self.supply(BATTERY, type="Battery", present=1, capacity=0, voltage_now=3666000,
                    charge_now=0, current_now=-85000, temp=-42, serial_number="private")
        self.supply(CHARGER, type="USB", online=0, constant_charge_current=0)
        for code, name in enumerate(("Charging", "Discharging", "Not charging", "Full"), 1):
            self.supply(BATTERY, status=name)
            self.expect(1, code, 0, 3666000, UNKNOWN, 0, -85000, -42, 0, 0)

    def test_absent_or_invalid_presence(self):
        self.supply(BATTERY, type="Battery", present=0, status="Charging", capacity=85)
        self.supply(CHARGER, type="USB", present=0, online=1)
        self.expect(0, *([UNKNOWN] * 9))
        self.supply(BATTERY, present="bad")
        self.expect(*([UNKNOWN] * 10))

    def test_malformed_data_is_not_serialized(self):
        bat = self.supply(BATTERY, type="Battery", status="Full\ninjection", capacity=101,
                          voltage_ocv="-1", charge_now=2**35, current_now="3mA",
                          temp="0\x00junk")
        (bat / "voltage_now").symlink_to(bat / "capacity")
        self.supply(CHARGER, type="USB", online=2, constant_charge_current="1"*80)
        self.expect(*([UNKNOWN] * 10))


if __name__ == "__main__":
    unittest.main()
