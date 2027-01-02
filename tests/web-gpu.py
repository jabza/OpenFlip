#!/usr/bin/env python3
"""When the browser may use the GPU: the steps of web-gpu.sh, on a made up phone."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "board/nokia-beatles/handset/rootfs/usr/libexec/openflip/web-gpu.sh"
SHELL = os.environ.get("OPENFLIP_TEST_SHELL", "sh").split()


class WebGpu(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.top = Path(scratch.name)
        self.state, self.env, self.node = self.top / "var/gpu", self.top / "run/env", self.top / "renderD128"
        self.calls = self.top / "calls"
        tools = self.top / "bin"
        tools.mkdir()
        # `modprobe msm` brings the node, or hangs the phone. `gpu` says what it draws.
        for name, text in (("modprobe", 'case "$1" in -r) rm -f "$NODE" ;; *) [ -e "$TOP/driver" ] || exit 1; : > "$NODE" ;; esac'),
                           ("udevadm", "exit 0"), ("sync", ""), ("openflip-gpu", '[ ! -e "$TOP/wrong" ]')):
            (tools / name).write_text(f'#!/bin/sh\necho "{name} $*" >> "$TOP/calls"\n{text}\n')
            (tools / name).chmod(0o755)
        (self.top / "driver").touch()
        self.install("one")
        self.path = f"{tools}:{os.environ['PATH']}"

    def install(self, system):
        (self.top / "release").write_text(f"NAME=OpenFlip\nBUILD_ID={system}\n")

    def step(self, name, **more):
        env = {"PATH": self.path, "TOP": str(self.top), "NODE": str(self.node), "OPENFLIP_GPU_STATE": str(self.state),
               "OPENFLIP_GPU_RUN": str(self.env.parent), "OPENFLIP_GPU_NODE": str(self.node),
               "OPENFLIP_GPU_RELEASE": str(self.top / "release"), **more}
        return subprocess.run([*SHELL, str(SCRIPT), name], env=env, stderr=subprocess.DEVNULL).returncode

    def service(self):
        """What systemd does with openflip-web-gpu.service. True when the browser gets the GPU."""
        if self.step("load"):
            result = "exec-condition"
        elif self.step("check"):
            result = "exit-code"
        else:
            self.assertEqual(self.step("ready"), 0)
            self.assertEqual(self.env.read_text(), f"OPENFLIP_WEB_RENDER_NODE={self.node}\n")
            return True
        self.assertEqual(self.step("ended", SERVICE_RESULT=result), 0)
        self.assertFalse(self.env.exists())
        return False

    def browse(self, result="success", status="0"):
        self.assertEqual(self.step("open"), 0)
        self.assertEqual(self.step("closed", SERVICE_RESULT=result, EXIT_STATUS=status), 0)
        return self.env.exists()

    def restart(self):
        self.env.unlink(missing_ok=True)
        self.node.unlink(missing_ok=True)
        self.calls.unlink(missing_ok=True)

    def test_works_and_checks_once(self):
        self.assertTrue(self.service())
        self.assertIn("openflip-gpu", self.calls.read_text())
        self.assertTrue(self.browse())
        self.restart()
        self.assertTrue(self.service())
        self.assertNotIn("openflip-gpu", self.calls.read_text())

    def test_draws_wrong(self):
        (self.top / "wrong").touch()
        self.assertFalse(self.service())
        self.assertFalse(self.node.exists())
        (self.top / "wrong").unlink()
        self.assertFalse(self.service())
        self.install("two")     # an update
        self.assertTrue(self.service())

    def test_hangs_the_phone_at_once(self):
        self.assertEqual(self.step("load"), 0)
        self.restart()
        self.assertFalse(self.service())
        self.assertNotIn("modprobe", self.calls.read_text() if self.calls.exists() else "")

    def test_hangs_the_phone_later(self):
        self.assertTrue(self.service())
        self.step("open")
        self.restart()          # perhaps only the battery
        self.assertTrue(self.service())
        self.step("open")
        self.restart()
        self.assertFalse(self.service())

    def test_goes_wrong_twice(self):
        for result, status in (("success", "3"), ("watchdog", "KILL"), ("signal", "SEGV"), ("core-dump", "ABRT")):
            with self.subTest(result=result):
                self.state.unlink(missing_ok=True)
                self.assertTrue(self.service())
                self.assertTrue(self.browse(result, status))
                self.assertFalse(self.browse(result, status))
                self.assertFalse(self.service())

    def test_forgives(self):
        self.assertTrue(self.service())
        for result, status in (("success", "3"), ("success", "0")) * 3:
            self.assertTrue(self.browse(result, status))
        for result, status in (("oom-kill", "KILL"), ("timeout", "TERM"), ("exit-code", "1")) * 2:
            self.assertTrue(self.browse(result, status))

    def test_no_driver(self):
        (self.top / "driver").unlink()
        self.assertFalse(self.service())
        self.assertFalse(self.state.exists())
        self.assertFalse(self.browse())
        self.assertFalse(self.state.exists())
        (self.top / "driver").touch()
        self.assertTrue(self.service())


if __name__ == "__main__":
    unittest.main()
