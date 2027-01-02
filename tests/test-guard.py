"""The limits of a RAM test, with a made-up clock and battery. python3 -B tests/test-guard.py"""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

GUARD = Path(__file__).resolve().parents[1] / "board/nokia-beatles/handset/rootfs-test/usr/libexec/openflip/test-guard.sh"
# Each pause of the script goes to the next line of the plan: uptime and voltage.
SLEEP = """#!/bin/sh
[ -s plan ] || exec kill -9 $PPID
read -r up uv < plan
sed -i 1d plan
echo "$up.00 0.00" > uptime
case $uv in -) rm -f gauge ;; *) echo "$uv" > gauge ;; esac
"""


class Guard(unittest.TestCase):
    def run_it(self, plan, long=False):
        """When it ended the test, by the made-up clock, or None."""
        with tempfile.TemporaryDirectory(prefix="openflip-guard-") as folder:
            folder = Path(folder)
            (folder / "uptime").write_text("20.00 0.00\n")
            (folder / "gauge").write_text("3900000\n")
            (folder / "plan").write_text("".join(f"{up} {uv}\n" for up, uv in plan))
            if long:
                (folder / "long").touch()
                (folder / "charger").write_text("force-discharge\n")
            for name, text in (("sleep", SLEEP), ("systemctl", "#!/bin/sh\n! grep -qs force charger || exit\ncp uptime ended\n"),
                               ("reboot", "#!/bin/sh\nexec kill -9 $PPID\n")):
                (folder / name).write_text(text)
                (folder / name).chmod(0o755)
            # Without a right to /dev/kmsg, or with one: no line from a test.
            text = GUARD.read_text()
            self.assertEqual(text.count("/dev/kmsg"), 1)
            (folder / "guard").write_text(text.replace("/dev/kmsg", "/dev/null"))
            subprocess.run(["sh", "guard"], cwd=folder, timeout=60, check=False, capture_output=True,
                           env=dict(os.environ, PATH=f"{folder}:{os.environ['PATH']}", OPENFLIP_GAUGE="gauge",
                                    OPENFLIP_UPTIME="uptime", OPENFLIP_CONSOLE="/dev/null", OPENFLIP_LONG="long",
                                    OPENFLIP_CHARGER="charger"))
            ended = folder / "ended"
            if long:
                self.assertEqual((folder / "charger").read_text(), "auto\n" if ended.exists() else "force-discharge\n")
            self.assertEqual((folder / "charger").exists(), long)
            return int(ended.read_text().split(".")[0]) if ended.exists() else None

    def test_time(self):
        self.assertIsNone(self.run_it([(up, 3900000) for up in range(22, 599, 10)]))
        self.assertEqual(self.run_it([(up, 3900000) for up in range(22, 700, 10)]), 602)
        self.assertEqual(self.run_it([(30, 3900000), (4000, "-"), (4002, "-")]), 4000)

    def test_four_hours_for_the_battery_test(self):
        self.assertEqual(self.run_it([(up, 3900000) for up in range(600, 15000, 600)], long=True), 14400)
        self.assertEqual(self.run_it([(up, 3399000) for up in range(600, 15000, 600)], long=True), 1800)

    def test_battery(self):
        self.assertEqual(self.run_it([(22, 4406000), (24, 4406000), (26, 4406000), (28, 4406000)]), 26)
        self.assertEqual(self.run_it([(22, 3399000), (24, 3399000), (26, 3399000), (28, 3399000)]), 26)
        self.assertIsNone(self.run_it([(22, 4406000), (24, 4406000), (26, 4405000), (28, 4406000)]))

    def test_unknown_battery(self):
        self.assertIn(self.run_it([(up, "-") for up in range(22, 200, 2)]), range(105, 115))

    def test_long_sleep(self):
        """After three minutes asleep the battery is unknown for a moment."""
        self.assertIsNone(self.run_it([(22, 3900000), (202, "-"), (204, 3900000), (206, 3900000), (399, "-"), (401, 3900000)]))


class Locked(unittest.TestCase):
    """The modem's storage only starts once the kernel refuses writes to the eMMC."""

    def locked(self, *disks):
        with tempfile.TemporaryDirectory(prefix="openflip-locked-") as folder:
            for at, (kind, ro) in enumerate(disks):
                disk = Path(folder, f"mmcblk{at}")
                (disk / "device").mkdir(parents=True)
                (disk / "device/type").write_text(kind + "\n")
                (disk / "ro").write_text(f"{ro}\n")
            return not subprocess.run(["sh", GUARD.with_name("test-locked.sh")], env=dict(os.environ, OPENFLIP_BLOCK=folder),
                                      capture_output=True, check=False).returncode

    def test_it(self):
        self.assertTrue(self.locked(("MMC", 1)))
        self.assertTrue(self.locked(("SD", 0), ("MMC", 1)))
        self.assertFalse(self.locked(("MMC", 0)))
        self.assertFalse(self.locked(("MMC", 1), ("MMC", 0)))
        self.assertFalse(self.locked(("SD", 1)))
        self.assertFalse(self.locked())


if __name__ == "__main__":
    unittest.main()
