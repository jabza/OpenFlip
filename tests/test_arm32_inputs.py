"""Validate staged ARM32 inputs without executing ADB, Node, QEMU or a JS engine."""
from contextlib import redirect_stdout
import io
from pathlib import Path
import runpy
import shutil
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
COMPARE = ROOT / "tests/web/compare-arm32.py"
PIN = "ab" * 20 + "\n"
PROFILE = "JSC_largeHeapSize=8388608\nJSC_useRegExpJIT=true\n"


class Arm32Inputs(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.kit = self.root / "out/nokia-beatles/stock-test"
        self.kit.mkdir(parents=True)
        self.script = self.root / "scripts/test-stock.py"
        self.script.parent.mkdir()
        shutil.copyfile(ROOT / "scripts/test-stock.py", self.script)
        (self.root / "webkit").mkdir()
        (self.root / "webkit/revision").write_bytes(PIN.encode())
        (self.kit / "arm32-revision").write_bytes(PIN.encode())
        self.profile = self.kit / "msm8905.env"
        self.profile.write_bytes(PROFILE.encode())

    def offline(self, script, *args):
        output = io.StringIO()
        with patch.object(sys, "argv", [str(script), *map(str, args)]), redirect_stdout(output), \
                patch("subprocess.run", side_effect=AssertionError("external process")), \
                patch("shutil.which", side_effect=AssertionError("device tool discovery")), \
                self.assertRaises(SystemExit) as result:
            runpy.run_path(str(script), run_name="__main__")
        return result.exception.code, output.getvalue()

    def test_profile_from_staged_copy_only(self):
        self.profile.write_bytes(("# Device settings \u2014 msm8905\n\n" + PROFILE).encode())
        code, output = self.offline(self.script, "--print-jsc-profile")
        self.assertEqual(code, 0)
        self.assertEqual(output, PROFILE.strip().replace("\n", " ") + "\n")
        (self.kit / "arm32-revision").write_bytes(b"0" * 40 + b"\n")
        code, _ = self.offline(self.script, "--jsc")
        self.assertIn("Outdated ARM32", code)

    def test_profile_must_be_complete_and_literal(self):
        for bad in ("", "JSC_useRegExpJIT=true", PROFILE * 2, PROFILE + "PATH=/tmp",
                    PROFILE + "JSC_custom=1", PROFILE.replace("8388608", "8388609"),
                    PROFILE.replace("true", "$(true)")):
            with self.subTest(settings=bad):
                self.profile.write_bytes(bad.encode())
                code, output = self.offline(self.script, "--print-jsc-profile")
                self.assertIn("Unexpected msm8905", code)
                self.assertFalse(output)

    def test_optional_fixtures_are_digest_checked_before_transport(self):
        for option, file in [("--wasmops", "wasmops.js"), ("--arm32-bench", "bench.js"),
                             ("--ox62-bench", "bench.js")]:
            path = self.kit / file
            path.write_bytes(b"changed")
            for args in ((option,), (option, path)):
                with self.subTest(args=args):
                    code, _ = self.offline(self.script, *args)
                    self.assertIn("Unexpected pinned ARM32 fixture " + file, code)
                    self.assertEqual(path.read_bytes(), b"changed")

    def test_comparison_reads_only_selected_shared_test_tree(self):
        source = self.root / "shared source/arm32/test"
        source.mkdir(parents=True)
        work = self.root / "work"
        work.mkdir()
        args = (COMPARE, work, work / "build", source)
        code, _ = self.offline(*args)
        self.assertIn("Missing shared ARM32 fixture regexp-random.js", code)
        (source / "regexp-random.js").write_bytes(b"changed")
        code, _ = self.offline(*args)
        self.assertIn("Unexpected pinned ARM32 fixture regexp-random.js", code)
        self.assertEqual(list(work.iterdir()), [])


if __name__ == "__main__":
    unittest.main()
