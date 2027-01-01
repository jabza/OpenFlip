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
int main(int argc, char **argv)
{
    struct power_snapshot p = power_read();
    if (argc == 2 && !strcmp(argv[1], "--display")) {
        struct power_display d = power_format(&p);
        return printf("%s\n%s\n%s\n%s\n", d.badge, d.battery, d.source, d.limits) < 0;
    }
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

    def display(self, badge, battery, source, limits=""):
        output = subprocess.check_output([self.exe, "--display"], cwd=self.root)
        lines = output.decode("ascii").splitlines()
        self.assertEqual(lines, [badge, battery, source, limits])
        self.assertLessEqual(len("TRIAL " + lines[0]), 12)
        for line in lines[1:]:
            self.assertLessEqual(len(line), 22)

    def test_high_voltage_overrides_capacity_and_preserves_usb_sample(self):
        for uv in (4400001, 4415700, 4466700, 4482000, 2147483647):
            self.supply(BATTERY, type="Battery", status="Charging", capacity=97, voltage_now=uv)
            self.supply(CHARGER, type="USB", online=1)
            self.display("HIGH V", "Above design voltage", "USB online")
            self.assertEqual(subprocess.check_output([self.exe], cwd=self.root).split()[4],
                             str(uv).encode("ascii"))

    def test_handset_checkpoint_and_separate_limit(self):
        self.supply(BATTERY, type="Battery", status="Charging", voltage_now=4349700)
        self.supply(CHARGER, type="USB", online=1, constant_charge_current=540000)
        self.display("4.35 V", "Battery --% / 4350 mV", "USB online", "Charge limit 540 mA")
        # The voltage limit is a synthetic addition to the recorded readings.
        self.supply(CHARGER, constant_charge_voltage_max=4400000)
        self.display("4.35 V", "Battery --% / 4350 mV", "USB online", "Limit 540mA / 4400mV")
        self.expect(UNKNOWN, 1, UNKNOWN, 4349700, UNKNOWN, UNKNOWN, UNKNOWN, UNKNOWN, 1, 540000)

    def test_voltage_rounding_and_design_bounds(self):
        self.supply(BATTERY, type="Battery", status="Discharging")
        for uv, badge, mv in [(3400000, "3.40 V", 3400), (3994800, "3.99 V", 3995),
                              (3995100, "4.00 V", 3995), (4400000, "4.40 V", 4400)]:
            self.supply(BATTERY, voltage_now=uv)
            self.display(badge, f"Battery --% / {mv} mV", "USB unknown")
        self.supply(BATTERY, voltage_now=3399999)
        self.display("--", "Voltage out of range", "USB unknown")
        self.expect(UNKNOWN, 2, UNKNOWN, 3399999, *([UNKNOWN] * 6))

    def test_no_ocv_or_charger_substitution(self):
        self.display("--", "Battery --% / -- mV", "USB unknown")
        self.supply(BATTERY, type="Battery", status="Charging", voltage_ocv=4100000, capacity=101)
        self.supply(CHARGER, type="USB", constant_charge_voltage_max=4375000)
        self.display("--", "Battery --% / -- mV", "External power", "Charge limit 4375 mV")
        self.supply(CHARGER, online=0)
        self.display("--", "Battery --% / -- mV", "USB offline", "Charge limit 4375 mV")
        self.supply(BATTERY, present=0)
        self.display("NO BAT", "No battery", "USB offline", "Charge limit 4375 mV")

    def test_percent_only_from_driver(self):
        self.supply(BATTERY, type="Battery", voltage_now=4100000)
        for percent in (0, 99, 100):
            self.supply(BATTERY, capacity=percent)
            self.display(f"{percent}%", f"Battery {percent}% / 4100 mV", "USB unknown")

    def test_charger_ranges_and_quantisation(self):
        self.supply(CHARGER, type="USB", online=1)
        for ua, uv, label in [(90000, 4000000, "Limit 90mA / 4000mV"),
                              (1440000, 4775000, "Limit 1440mA / 4775mV"),
                              (540000, 4400001, "Charge limit 540 mA"),
                              (90001, 4400000, "Charge limit 4400 mV"),
                              (0, 3999999, ""), (1440001, 4775001, ""),
                              ("invalid", "4300000 mV", "")]:
            self.supply(CHARGER, constant_charge_current=ua, constant_charge_voltage_max=uv)
            self.display("--", "Battery --% / -- mV", "USB online", label)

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
