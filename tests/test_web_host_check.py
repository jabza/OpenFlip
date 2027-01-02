"""Offline checks of WPE host compiler arguments. No ARM toolchain or engine needed."""
from contextlib import redirect_stderr, redirect_stdout
import io
import json
import os
from pathlib import Path
import runpy
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import Mock, patch


ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "scripts/web-host-check.py"


class WebHostCheck(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.work = Path(temp.name)
        self.sdk = self.work / "sdk"
        self.sysroot = self.sdk / "sysroot"
        (self.sysroot / "usr/include").mkdir(parents=True)
        tools = self.sdk / "host/bin"
        tools.mkdir(parents=True)
        for name in ("arm-linux-gcc", "pkg-config"):
            (tools / name).touch(mode=0o755)
        (self.work / "webkit-src").mkdir()
        revision = (ROOT / "webkit/revision").read_text().strip()
        name = "wpe-arm32-" + revision
        self.receipt = self.work / "webkit-src/openflip-source.json"
        self.receipt.write_text(json.dumps({"source": name, "revision": revision}))
        self.home = f"CMAKE_HOME_DIRECTORY:INTERNAL={self.work / 'webkit-src' / name}\n"
        self.build = self.work / "build"
        (self.build / "lib").mkdir(parents=True)
        self.library = self.build / "lib/libWPEWebKit-2.0.so"
        self.cache = self.build / "CMakeCache.txt"
        self.cache.write_text(self.home + f"Soup3_LIBRARY:FILEPATH={self.sysroot}/usr/lib/libsoup-3.0.so\n")
        features = ("2022_GLIB_API", "WPE_PLATFORM_HEADLESS", "BUBBLEWRAP_SANDBOX", "WEBASSEMBLY")
        (self.build / "cmakeconfig.h").write_text("".join(f"#define ENABLE_{f} 1\n" for f in features))

    def invoke(self, *args):
        commands = []

        def query(command, **kwargs):
            if command[1] == "-print-sysroot":
                return str(self.sysroot)
            if command[1] in ("--cflags", "--libs"):
                self.assertEqual("libsystemd" in command, "--tool" in args)
                return "-lgio-2.0" if command[1] == "--libs" else ""
            # Use the actual manifest generator, even for the mock compiler.
            self.assertEqual(command[-1], ROOT / "scripts/web-tools-header.py")
            self.assertEqual(kwargs["cwd"], ROOT)
            return subprocess.check_output(command, **kwargs)

        def compile_unit(command, **kwargs):
            if ROOT / "scripts/web-blocklist.py" in command:
                commands.append(command)
                return
            scratch = Path(next(flag[2:] for flag in map(str, command) if flag.startswith("-I")))
            self.assertTrue((scratch / "host-form.h").is_file())
            manifest = scratch / "web-tools.h"
            if "--tool" in args:
                self.assertIn("web_tools[]", manifest.read_text())
            else:
                self.assertFalse(manifest.exists())
            commands.append(command)

        with patch.dict(os.environ, WORK=str(self.work), WPE_OUT=str(self.build)), \
                patch.object(sys, "argv", [str(SCRIPT), "--sdk", str(self.sdk), *map(str, args)]), \
                redirect_stdout(io.StringIO()):
            main = runpy.run_path(str(SCRIPT))["main"]
            compiler = Mock(check_output=query, run=compile_unit)
            with patch.dict(main.__globals__, public_headers=lambda *args: None, subprocess=compiler):
                main()
        return commands

    def test_rejects_previous_checkout_and_previous_headers(self):
        self.cache.write_text("CMAKE_HOME_DIRECTORY:INTERNAL=/old/checkout\n")
        for message in ("WPE_OUT was not configured", "Stale ARM32"):
            with redirect_stderr(io.StringIO()) as errors, self.assertRaises(SystemExit):
                self.invoke("--tool")
            self.assertIn(message, errors.getvalue())
            self.receipt.write_text('{"source": "old"}')

    def test_compile_units_and_scratch_files(self):
        for options, expected in (((), ["host-smoke"]), (("--tool",), ["tool-host", "keypad", "film"])):
            commands = self.invoke(*options)
            self.assertEqual([cmd[cmd.index("-c") - 1].stem for cmd in commands], expected)
            for cmd, unit in zip(commands, expected):
                self.assertEqual(cmd[-3:-1], ["-c", "-o"])
                self.assertEqual(cmd[-1].name, unit + ".o")
                self.assertFalse(cmd[-1].parent.exists())

    def test_tool_output_and_legacy_smoke_link(self):
        self.library.touch()
        binary = self.work / "output"
        for options, expected in ((("--link",), ["host-smoke.c"]),
                                  (("--tool", "--output"), ["tool-host.c", "keypad.c", "film.c"])):
            command, = self.invoke(*options, binary)
            self.assertEqual([p.name for p in command if str(p).endswith(".c")], expected)
            self.assertIn("-lWPEWebKit-2.0", command)
            self.assertIn("-lgio-2.0", command)
            self.assertEqual(command[-2:], ["-o", binary])

    def test_blocker_is_a_library_beside_its_table(self):
        self.library.touch()
        folder = self.work / "blocker"
        _, command, table = self.invoke("--tool", "--link", self.work / "output", "--blocker", folder)
        self.assertEqual([p.name for p in command if str(p).endswith(".c")], ["blocker.c"])
        self.assertTrue({"-shared", "-fPIC", "-lWPEWebKit-2.0"} <= set(map(str, command)))
        self.assertEqual(command[-2:], ["-o", folder / "blocker.so"])
        self.assertEqual(table[-1], folder / "blocklist")

    def test_tool_rejects_missing_engine_or_wrong_sdk(self):
        for reason in ("not built yet", "not configured with this SDK"):
            with redirect_stderr(io.StringIO()) as errors, self.assertRaises(SystemExit) as rejected:
                self.invoke("--tool", "--output", self.work / "output")
            self.assertEqual(rejected.exception.code, 2)
            self.assertIn(reason, errors.getvalue())
            self.library.touch()
            self.cache.write_text(self.home + "Soup3_LIBRARY:FILEPATH=/other/usr/lib/libsoup-3.0.so\n")


if __name__ == "__main__":
    unittest.main()
