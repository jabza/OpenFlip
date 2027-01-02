"""Check the power parts of the merged board description. No phone needed.

  python3 -B scripts/handset-kernel.py --dtb-only
  python3 -B tests/power-dt.py [DTB]    (default WORK/handset/openflip-beatles.dtb)
"""
import importlib.util
import os
from pathlib import Path
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
WORK = Path(os.environ.get("WORK", Path.home() / ".cache/openflip"))
DTB = Path(sys.argv.pop(1)) if len(sys.argv) > 1 else WORK / "handset/openflip-beatles.dtb"
PMIC = "/soc@0/spmi@200f000/pmic@0"
TLMM = "/soc@0/pinctrl@1000000"
OPPS = "/cpu-opp-table"


def fdt(*args):
    done = subprocess.run(["fdtget", *args[:-1], DTB, *args[-1]], text=True, capture_output=True)
    return done.stdout.split("\n")[:-1] if not done.returncode else None


def words(node, key, kind="u"):
    value = fdt("-t", kind, (node, key))
    return value and ([int(word) for word in value[0].split()] if kind == "u" else value[0])


def children(node):
    return fdt("-l", (node,)) or []


def has(node, key):
    return key in (fdt("-p", (node,)) or [])


def by_phandle(wanted, node="/"):
    if words(node, "phandle") == [wanted]:
        return node
    for child in children(node):
        found = by_phandle(wanted, node.rstrip("/") + "/" + child)
        if found:
            return found
    return None


class PowerDescription(unittest.TestCase):
    def test_battery_and_charger_limits(self):
        """Values from the phone. A change here is a change to charging."""
        self.assertEqual(words(PMIC + "/charger@1000", "qcom,fast-charge-safe-current"), [540000])
        self.assertEqual(words(PMIC + "/charger@1000", "qcom,fast-charge-safe-voltage"), [4375000])
        self.assertEqual(words("/battery", "voltage-max-design-microvolt"), [4400000])
        self.assertEqual(words("/battery", "voltage-min-design-microvolt"), [3400000])
        self.assertEqual(words("/battery", "charge-full-design-microamp-hours"), [1500000])

    def test_battery_temperature(self):
        """The limits of the phone's first software, and the channels in the order that the driver reads them."""
        charger = PMIC + "/charger@1000"
        for name, value in {"cold-bat-decidegc": 10, "cool-bat-decidegc": 150, "warm-bat-decidegc": 450,
                            "overheat-bat-decidegc": 550, "cool-bat-mv": 4400, "warm-bat-mv": 4100,
                            "ibatmax-cool-ma": 370, "ibatmax-warm-ma": 450}.items():
            self.assertEqual(words(charger, "qcom," + name), [value], name)
        adc, = words(PMIC + "/adc@3100", "phandle")
        self.assertEqual(words(charger, "io-channels"), [adc, 0x30, adc, 0xe, adc, 0xf])
        self.assertEqual(words(PMIC + "/adc@3100/channel@30", "reg"), [0x30])

    def test_model_uses_this_battery(self):
        spec = importlib.util.spec_from_file_location("model", ROOT / "tests/battery-model.py")
        model = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(model)
        flat = [number for row in model.TABLE for number in row]
        self.assertEqual(words("/battery", "ocv-capacity-table-0"), flat)
        self.assertEqual([model.EMPTY], words("/battery", "voltage-min-design-microvolt"))

    def test_gauge_references(self):
        adc = words(PMIC + "/adc@3100", "phandle")
        self.assertEqual(words(PMIC + "/vm-bms@4000", "io-channels"), [*adc, 9, *adc, 6, *adc, 10])
        channels = {words(PMIC + "/adc@3100/" + name, "reg")[0] for name in children(PMIC + "/adc@3100")}
        self.assertEqual(channels, {6, 9, 10, 14, 15, 0x30})
        self.assertEqual(words(PMIC + "/adc@3100/channel@6", "qcom,pre-scaling"), [1, 3])

    def test_wake_sources(self):
        self.assertTrue(has("/keypad", "wakeup-source"))
        self.assertTrue(has("/soc@0/remoteproc@4080000/smd-edge", "wakeup-source"))
        keys = children("/gpio-keys")
        self.assertEqual(len(keys), 4)
        for key in keys:
            self.assertTrue(has("/gpio-keys/" + key, "wakeup-source"), key)
        self.assertEqual(words(PMIC + "/rtc@6000", "compatible", "s"), "qcom,pm8941-rtc")

    def test_numbers_mean_what_the_overlay_says(self):
        self.assertEqual(words(by_phandle(0x12), "opp-level"), [4])
        self.assertEqual(words(by_phandle(0x14), "compatible", "s"), "qcom,gcc-msm8909")
        self.assertEqual(by_phandle(0x27), TLMM)
        bus = [words(by_phandle(number), "compatible", "s") for number in words("/soc@0/usb@78d9000", "interconnects")[::2]]
        self.assertEqual(bus, ["qcom,msm8909-pcnoc", "qcom,msm8909-bimc"])

    def test_buses(self):
        """Everything that reads memory over the peripheral bus says so."""
        pcnoc, bimc = words("/soc@0/usb@78d9000", "interconnects")[::2]
        for node, master in (("usb@78d9000", 5), ("spi@78b9000", 4), ("sdhci@7824000", 7), ("sdhci@7864000", 8)):
            self.assertEqual(words("/soc@0/" + node, "interconnects"), [pcnoc, master, bimc, 6], node)
        for node in ("sdhci@7824000", "sdhci@7864000"):
            speeds = by_phandle(words("/soc@0/" + node, "operating-points-v2")[0])
            steps = sorted((words(f"{speeds}/{name}", "opp-hz")[1], *words(f"{speeds}/{name}", "opp-peak-kBps")) for name in children(speeds))
            self.assertEqual(steps[-1], (200000000, 800000))    # the card's clock goes no higher: gcc-msm8909.c
            self.assertTrue(all(peak == 4 * hz // 1000 for hz, peak in steps), steps)

    def test_torch(self):
        self.assertEqual(words("/torch", "clocks"), [0x14, 102])
        self.assertEqual(words("/torch", "color"), [0])
        self.assertEqual(words("/torch", "function", "s"), "torch")
        off = by_phandle(words("/torch", "pinctrl-0")[0])
        on = by_phandle(words("/torch", "pinctrl-1")[0])
        self.assertEqual((words(off, "pins", "s"), words(off, "function", "s")), ("gpio32", "gpio"))
        self.assertTrue(has(off, "output-low"))
        self.assertEqual((words(on, "pins", "s"), words(on, "function", "s")), ("gpio32", "cam_gp1_clk"))

    def test_crash_log_has_its_own_memory(self):
        base, size = words("/memory@80000000", "reg")
        node = "/reserved-memory/ramoops@9fa80000"
        start, length = words(node, "reg")
        # The loader computes this place itself and reads it: lk2nd/ramoops/ramoops.c.
        self.assertEqual((start, length), (0x9fa80000, 0x80000))
        self.assertLessEqual(start + length, base + size)
        for name in children("/reserved-memory"):
            other = "/reserved-memory/" + name
            region = words(other, "reg") or words(other, "alloc-ranges")
            self.assertTrue(region, name)
            if other != node:
                self.assertTrue(region[0] + region[1] <= start or region[0] >= start + length, name)

    def test_processor_steps(self):
        steps = sorted((words(f"{OPPS}/{name}", "opp-hz")[1], name) for name in children(OPPS))
        self.assertEqual([name for _, name in steps if has(f"{OPPS}/{name}", "opp-suspend")], [steps[0][1]])
        for _, name in steps:
            level = by_phandle(words(f"{OPPS}/{name}", "required-opps")[0])
            self.assertGreaterEqual(words(level, "opp-level")[0], 4, name)
        for core in ("cpu0-2-thermal", "cpu1-3-thermal"):
            crit = f"/thermal-zones/{core}/trips/cpu_crit"
            self.assertEqual((words(crit, "type", "s"), words(crit, "temperature")), ("critical", [100000]))


if __name__ == "__main__":
    if not DTB.is_file():
        raise SystemExit(f"{DTB} is missing. Run scripts/handset-kernel.py --dtb-only first.")
    unittest.main()
