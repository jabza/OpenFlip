"""Offline ARM staging checks. Synthetic fixtures only, no wireless interface."""
from importlib.util import module_from_spec, spec_from_file_location
import os
from pathlib import Path
import runpy
import tempfile
import unittest
from unittest.mock import patch

HERE = Path(__file__).resolve().parent
spec = spec_from_file_location("wifi", HERE.parent / "scripts/wifi-userspace.py")
wifi = module_from_spec(spec)
spec.loader.exec_module(wifi)
image = runpy.run_path(str(HERE / "test_web_runtime_audit.py"))["image"]
LIBC = "libc.so.6"
LOADER = wifi.LOADER
NL, GENL = "libnl-3.so.200", "libnl-genl-3.so.200"


@unittest.skipUnless(os.name == "posix", "staged permissions and symlinks require Linux")
class WifiUserspace(unittest.TestCase):
    def setUp(self):
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.target, self.base, self.net = root / "ram", root / "base/target", root / "radio/target"
        for directory in (self.target, self.base, self.net):
            (directory / "usr/lib").mkdir(parents=True)
            (directory / "usr/bin").mkdir()
        (self.target / "lib").mkdir()
        (self.target / "lib" / LOADER).symlink_to("../usr/lib/" + LOADER)
        for directory in (self.target, self.base):
            for name, deps in ((LOADER, ()), (LIBC, (LOADER,)), ("libresolv.so.2", (LIBC,))):
                (directory / "usr/lib" / name).write_bytes(image(*deps, soname=name))
        self.install("openflip-shell", self.target, LIBC)
        self.install("openflip-web-host", self.target, LIBC)
        self.install("iw", self.net, LIBC, GENL)
        self.install("wpa_supplicant", self.net, LIBC, GENL)
        self.install("wpa_cli", self.net, LIBC)
        self.busybox = self.install("busybox", self.base, LIBC, "libresolv.so.2")
        self.busybox.write_bytes(self.busybox.read_bytes() + b"\0udhcpc\0")
        (self.base / "usr/bin/udhcpc").symlink_to("../bin/busybox")
        self.lib = self.net / "usr/lib"
        (self.lib / GENL).write_bytes(image(NL, LIBC, soname=GENL))
        (self.lib / (NL + ".26")).write_bytes(image(LIBC, soname=NL))
        (self.lib / NL).symlink_to(NL + ".26")
        # The package output includes a separate libc. It must never replace
        # the existing loader/GLIBC pair from the base rootfs.
        (self.lib / LIBC).write_bytes(b"not the base")
        (self.lib / "unrelated.so").write_bytes(b"unused")
        (self.net / "etc").mkdir()
        (self.net / "etc/wpa_supplicant.conf").write_bytes(b"do not stage")
        self.symbols = self.enterContext(patch.object(wifi, "symbols", return_value=(set(), set())))

    @staticmethod
    def install(name, root, *deps, **kwargs):
        path = root / "usr/bin" / name
        path.write_bytes(image(*deps, interpreter=wifi.audit["LOADER"], **kwargs))
        path.chmod(0o755)
        return path

    def stage(self):
        return wifi.stage(self.target, self.net, self.base)

    def snapshot(self):
        return {str(p.relative_to(self.target)): p.read_bytes()
                for p in self.target.rglob("*") if p.is_file()}

    def reject(self, reason):
        before = self.snapshot()
        with self.assertRaisesRegex((ValueError, OSError), reason):
            self.stage()
        self.assertEqual(self.snapshot(), before)

    def test_allowlist_and_second_pass(self):
        before = self.snapshot()
        count, size = self.stage()
        after = self.snapshot()
        expected = {"usr/bin/" + name for name in wifi.TOOLS} | {"usr/lib/" + name for name in (NL, GENL)}
        self.assertEqual(after.keys() - before.keys(), expected)
        self.assertEqual((count, size), (6, sum(len(after[name]) for name in expected)))
        self.assertTrue(before.items() <= after.items())
        self.assertEqual(after["usr/bin/udhcpc"], self.busybox.read_bytes())
        for name in wifi.TOOLS:
            self.assertEqual((self.target / "usr/bin" / name).stat().st_mode & 0o7777, 0o700)
        self.assertEqual(self.stage(), (0, 0))

    def test_mismatched_runtime(self):
        (self.target / "usr/lib" / LIBC).write_bytes(image(soname=LIBC))
        self.reject("conflicting existing libc")

    def test_shadowed_library(self):
        (self.target / "lib" / LIBC).write_bytes(b"other")
        self.reject("shadowed library")

    def test_existing_dependency_conflict(self):
        (self.target / "usr/lib" / NL).write_bytes(b"other")
        self.reject("conflicting existing")

    def test_missing_second_level_dependency(self):
        (self.lib / NL).unlink()
        self.reject("No such file")

    def test_bad_abi_or_soname(self):
        self.install("iw", self.net, LIBC, machine=62)
        self.reject("ARM EABI5")
        self.install("iw", self.net, LIBC, GENL)
        (self.lib / NL).write_bytes(image(LIBC, soname="other.so"))
        self.reject("DT_SONAME")

    def test_no_other_dependencies_or_search_paths(self):
        self.install("iw", self.net, LIBC, "other.so")
        self.reject("unexpected Wi-Fi dependency")
        self.install("iw", self.net, LIBC, runpath="/other")
        self.reject("RPATH")

    def test_only_known_build_rpath_is_removed_on_a_copy(self):
        original = image(NL, LIBC, soname=GENL, runpath="/other")
        (self.lib / GENL).write_bytes(original)

        def strip(command, **kwargs):
            self.assertNotEqual(command[-1], self.lib / GENL)
            self.assertEqual(command[1], "--remove-rpath")
            command[-1].write_bytes(image(NL, LIBC, soname=GENL))

        with patch.object(wifi.subprocess, "check_output", return_value="/other") as inspect:
            self.reject("unexpected libnl-genl")
            inspect.return_value = str(self.net.parent / "build/libnl-3.12.0/lib/.libs")
            with patch.object(wifi.subprocess, "run", side_effect=strip):
                self.assertEqual(self.stage()[0], 6)
        self.assertEqual((self.lib / GENL).read_bytes(), original)

    def test_missing_busybox_applet(self):
        self.busybox.write_bytes(image(LIBC, interpreter=wifi.audit["LOADER"]))
        self.reject("BusyBox udhcpc")

    def test_no_directory_redirect(self):
        (self.target / "usr/bin").rename(self.target / "real-bin")
        (self.target / "usr/bin").symlink_to("../real-bin")
        self.reject("staging directory")

    def test_unresolved_strong_import(self):
        self.symbols.side_effect = lambda path: ({"send@GLIBC_9"} if path.name == "iw" else set(), set())
        self.reject("unresolved ARM imports")


class DynamicSymbols(unittest.TestCase):
    def test_versions_weak_and_hidden(self):
        rows = """
          1: 00000000 0 FUNC GLOBAL DEFAULT UND memcpy@GLIBC_2.4 (2)
          2: 00000000 0 FUNC WEAK DEFAULT UND optional
          3: 00100001 4 FUNC WEAK DEFAULT 10 send@@GLIBC_2.4
          4: 00100002 4 FUNC GLOBAL HIDDEN 10 internal
          5: 00100003 4 FUNC GLOBAL DEFAULT 10 prev@GLIBC_2.4
        """
        with patch.object(wifi.subprocess, "run") as readelf:
            readelf.return_value = wifi.subprocess.CompletedProcess([], 0, rows, "")
            self.assertEqual(wifi.symbols(Path("libc.so.6")), (
                {"memcpy@GLIBC_2.4"}, {"send", "send@GLIBC_2.4", "prev@GLIBC_2.4"}))


if __name__ == "__main__":
    unittest.main()
