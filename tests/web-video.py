#!/usr/bin/env python3
"""When the browser gets the video decoder: web-video.sh on a made up phone."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "board/nokia-beatles/handset/rootfs/usr/libexec/openflip/web-video.sh"
SHELL = os.environ.get("OPENFLIP_TEST_SHELL", "sh").split()


class WebVideo(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.top = Path(scratch.name)
        self.firmware, self.mark = self.top / "var/firmware/venus.mbn", self.top / "var/video"
        self.kaios, self.calls = self.top / "system", self.top / "calls"
        (self.top / "var").mkdir()
        tools = self.top / "bin"
        tools.mkdir()
        # KaiOS' partition is a folder here, and "mount" copies it.
        for name, text in (("modprobe", '[ ! -e "$TOP/hangs" ] || kill -9 $PPID; [ ! -e "$TOP/refuses" ]'), ("udevadm", "exit 0"), ("sync", ""),
                           ("mount", 'for d; do :; done; from=$(($# - 1)); eval "from=\\${$from}"; [ -d "$from" ] && cp -r "$from/." "$d"'),
                           ("umount", 'rm -rf "$1"/*')):
            (tools / name).write_text(f'#!/bin/sh\necho "{name} $*" >> "$TOP/calls"\n{text}\n')
            (tools / name).chmod(0o755)
        self.path = f"{tools}:{os.environ['PATH']}"
        self.install("one")

    def install(self, system):
        (self.top / "release").write_text(f"NAME=OpenFlip\nBUILD_ID={system}\n")

    def start(self):
        """What the browser's start makes of it: the programs that ran."""
        self.calls.unlink(missing_ok=True)
        env = {"PATH": self.path, "TOP": str(self.top), "OPENFLIP_VIDEO_FIRMWARE": str(self.firmware), "OPENFLIP_VIDEO_MARK": str(self.mark),
               "OPENFLIP_VIDEO_KAIOS": str(self.kaios), "OPENFLIP_VIDEO_RUN": str(self.top / "run"),
               "OPENFLIP_VIDEO_RELEASE": str(self.top / "release")}
        self.code = subprocess.run([*SHELL, str(SCRIPT)], env=env, stderr=subprocess.DEVNULL).returncode
        return [line.split()[0] for line in self.calls.read_text().splitlines()] if self.calls.exists() else []

    def save(self):
        self.firmware.parent.mkdir()
        self.firmware.write_bytes(b"\x7fELF")

    def test_saved_by_the_installer(self):
        self.save()
        self.assertEqual(self.start(), ["sync", "modprobe", "udevadm"])
        self.assertEqual(self.code, 0)
        self.assertFalse(self.mark.exists())

    def test_from_kaios(self):
        (self.kaios / "etc/firmware").mkdir(parents=True)
        (self.kaios / "etc/firmware/venus.mbn").write_bytes(b"\x7fELF own")
        self.assertIn("modprobe", self.start())
        self.assertEqual(self.firmware.read_bytes(), b"\x7fELF own")
        self.assertEqual(self.firmware.stat().st_mode & 0o777, 0o600)
        self.assertNotIn("mount", self.start())

    def test_without_firmware(self):
        self.assertEqual(self.start(), [])
        self.assertEqual(self.code, 0)
        self.kaios.mkdir()      # OpenFlip is there now
        self.assertEqual(self.start(), ["mount", "umount"])
        self.assertEqual(self.code, 0)
        self.assertFalse(self.firmware.exists())

    def test_no_second_hang(self):
        self.save()
        (self.top / "hangs").touch()
        self.start()
        self.assertNotEqual(self.code, 0)
        self.assertEqual((self.start(), self.code), ([], 0))
        self.install("two")     # an update tries again
        (self.top / "hangs").unlink()
        self.assertIn("modprobe", self.start())
        self.assertFalse(self.mark.exists())

    def test_driver_refuses(self):
        self.save()
        (self.top / "refuses").touch()
        self.assertEqual(self.start(), ["sync", "modprobe"])
        self.assertEqual(self.code, 0)
        self.assertFalse(self.mark.exists())


if __name__ == "__main__":
    unittest.main()
