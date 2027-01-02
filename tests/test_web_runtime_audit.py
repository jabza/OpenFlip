"""Offline, sectionless ARM ELF fixtures. No cross compiler, network or emulator."""
from pathlib import Path
import os
import re
import runpy
from struct import pack
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "scripts/web-runtime-audit.py"
PROFILE = runpy.run_path(str(SCRIPT))
HOST = "/usr/bin/openflip-web-host"
WPE = "libWPEWebKit-2.0.so.1"
LOADER = "/lib/ld-linux-armhf.so.3"


def image(*deps, interpreter=None, machine=40, runpath=None, soname=None):
    strings = bytearray(b"\0")
    entries = []
    for dep in deps:
        entries.append((1, len(strings)))
        strings.extend(dep.encode() + b"\0")
    if runpath is not None:
        entries.append((29, len(strings)))
        strings.extend(runpath.encode() + b"\0")
    if soname:
        entries.append((14, len(strings)))
        strings.extend(soname.encode() + b"\0")
    interp = interpreter.encode() + b"\0" if interpreter else b""
    dynamic = b"".join(pack("<II", *entry) for entry in
                       [*entries, (5, 256), (10, len(strings)), (0, 0)])
    header = pack("<16sHHIIIIIHHHHHH", b"\x7fELF\x01\x01\x01", 3, machine, 1, 148,
                  52, 0, 0x05000400, 52, 32, 3, 0, 0, 0)
    size = 256 + len(strings)
    load = pack("<8I", 1, 0, 0, 0, size, size, 5, 4)
    dyn = pack("<8I", 2, 192, 192, 0, len(dynamic), len(dynamic), 4, 4)
    program = pack("<8I", 3 if interp else 0, 148, 148, 0, len(interp), len(interp), 4, 1)
    return (header + load + dyn + program + interp).ljust(192, b"\0") + dynamic.ljust(64, b"\0") + strings


@unittest.skipUnless(os.name == "posix", "staged permissions and symlinks need Linux/WSL")
class RuntimeAudit(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name) / "target"
        self.root.mkdir()
        (self.root / "lib").symlink_to("usr/lib")
        self.put(HOST, image(WPE, interpreter=LOADER))
        for path in PROFILE["HELPERS"]:
            self.put(path, image("libc.so.6", interpreter=LOADER))
        for path in PROFILE["MODULES"]:
            self.put(path, image("liba.so"))
        self.put("/usr/lib/" + WPE, image("liba.so", soname=WPE))
        self.put("/usr/lib/ld-linux-armhf.so.3", image())
        self.put("/usr/lib/libc.so.6", image("ld-linux-armhf.so.3"))
        self.put("/usr/lib/liba.so", image("libb.so", runpath=""))
        self.put("/usr/lib/libb.so.1", image("liba.so"))
        (self.root / "usr/lib/libb.so").symlink_to("/usr/lib/libb.so.1")
        for path in PROFILE["DATA"]:
            self.put(path, b"\x00\x01\x00\x00" if path.endswith(".ttf") else b"fixture")
        self.put(PROFILE["BLOCKER"], image("liba.so"))
        self.put(PROFILE["BLOCKER_TABLE"], b"fixture")
        self.put("/etc/ssl/certs/ca-certificates.crt", b"-----BEGIN CERTIFICATE-----\n-----END CERTIFICATE-----")

    def put(self, name, data, mode=0o755):
        path = self.root / name.lstrip("/")
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        path.chmod(mode)
        return path

    def check(self, *errors, base=False, options=()):
        command = [sys.executable, SCRIPT, self.root, *options]
        if base:
            command.append("--base")
        result = subprocess.run(command, text=True, capture_output=True)
        self.assertEqual(result.returncode, int(bool(errors)), result.stdout + result.stderr)
        for error in errors:
            self.assertIn(error, result.stdout)
        return result.stdout

    def test_tls_reads_the_certificates(self):
        self.put("/usr/lib/gio/modules/libgiognutls.so", image("libgnutls.so.30"))
        tls = image("liba.so")
        self.put("/usr/lib/libgnutls.so.30", tls)
        self.check("libgnutls.so.30: doesn't read", base=True)
        self.check("libgnutls.so.30: doesn't read")
        self.put("/usr/lib/libgnutls.so.30", tls + b"\0/etc/ssl/certs/ca-certificates.crt\0")
        self.check()

    def test_base_profile_does_not_certify_the_browser(self):
        for path in (HOST, "/usr/lib/" + WPE, "/usr/libexec/wpe-webkit-2.0/WPEWebProcess"):
            (self.root / path.lstrip("/")).unlink()
        result = self.check(base=True)
        self.assertIn("OPENFLIP_WPE_RUNTIME_BASE_OK", result)
        self.assertNotIn("OPENFLIP_WPE_RUNTIME_OK", result)
        self.check(HOST, WPE, "WPEWebProcess")
        (self.root / "usr/lib/gio/modules/libgiognutls.so").unlink()
        (self.root / "usr/bin/bwrap").unlink()
        (self.root / "etc/ssl/certs/ca-certificates.crt").unlink()
        self.check("libgiognutls", "bwrap", "ca-certificates", base=True)

    def test_recursive_cycle_and_target_absolute_links(self):
        first = self.check()
        self.assertIn("OPENFLIP_WPE_RUNTIME_OK", first)
        self.assertEqual(first, self.check())
        self.put("/usr/lib/libb.so.1", image("libmissing.so"))
        self.check("missing DT_NEEDED libmissing.so")

    def test_loader_and_helpers(self):
        (self.root / "usr/lib/ld-linux-armhf.so.3").unlink()
        (self.root / "usr/bin/bwrap").chmod(0o644)
        for name in ("WPEWebProcess", "WPENetworkProcess", "WPEGPUProcess"):
            (self.root / "usr/libexec/wpe-webkit-2.0" / name).unlink()
        self.check(LOADER, "bwrap: not executable", "WPEWebProcess:", "WPENetworkProcess:", "WPEGPUProcess:")

    def test_escaping_links_and_loop(self):
        outside = self.root.parent / "outside"
        outside.write_bytes(image())
        path = self.root / "usr/lib/libb.so"
        path.unlink()
        path.symlink_to("../../../outside")
        self.check("link escapes target")
        path.unlink()
        path.symlink_to(outside)
        self.check("missing DT_NEEDED libb.so")
        path.unlink()
        path.symlink_to("libb.so")
        self.check("symlink loop")

    def test_wrong_binary_or_unsafe_dependency(self):
        for payload, error in [
            (image(machine=62), "ARM EABI5"),
            (image().replace(b"ELF\x01", b"ELF\x02"), "ELF32"),
            (image()[:-2], "truncated"),
            (image("../liboutside.so"), "invalid DT_NEEDED"),
            (image(runpath="/usr/local/lib"), "RUNPATH"),
        ]:
            with self.subTest(error=error):
                self.put("/usr/lib/liba.so", payload)
                self.check(error)

    def test_playback_has_the_film_plugin(self):
        self.put("/usr/lib/" + WPE, image("liba.so", "libgstreamer-1.0.so.0", soname=WPE))
        self.put("/usr/lib/libgstreamer-1.0.so.0", image("libc.so.6"))
        for path in (*PROFILE["PLAYBACK_MODULES"], *PROFILE["PLAYBACK_DATA"]):
            self.put(path, image("liba.so"))
        self.check("libgstopenflipfilm.so: missing", options=["--playback"])
        self.check(base=True, options=["--playback"])
        self.put(PROFILE["FILM_PLUGIN"], image("liba.so"))
        self.check(options=["--playback"])

    def test_every_plugin_of_the_recipe_is_taken_along(self):
        # 1.0.0-rc.1 was built with the video chip's, but left it out. So the processor decoded every film.
        recipe = (SCRIPT.parents[1] / "configs/wpe-playback.fragment").read_text()
        built = re.findall(r"^BR2_PACKAGE_GST1_PLUGINS_(\w+?)_PLUGIN_(\w+)=y", recipe, re.M)
        names = {"TYPEFIND": "typefindfunctions", "V4L2": "video4linux2", "VIDEOPARSERS": "videoparsersbad", ("BAD", "OPUS"): "opusparse"}
        built = {names.get(one, names.get(one[1], one[1].lower())) for one in built if one[1] != "V4L2_PROBE"}
        # "vpx" makes the film of a test. The first part comes with GStreamer, and the last with its own package.
        self.assertEqual({"coreelements", "libav"} | built - {"vpx"}, set(PROFILE["PLAYBACK_PLUGINS"]))

    def test_the_host_has_its_ad_blocker(self):
        for name in ("BLOCKER", "BLOCKER_TABLE"):
            (self.root / PROFILE[name].lstrip("/")).unlink()
        self.check("blocker.so: missing", "blocklist: missing")
        self.check(base=True)

    def test_host_must_link_pinned_abi(self):
        self.put(HOST, image("libc.so.6", interpreter=LOADER))
        self.check("host lacks DT_NEEDED")
        self.put(HOST, image(WPE, interpreter="/lib/ld-linux.so.3"))
        self.check("unexpected ARM interpreter")
        self.put(HOST, image(WPE))
        self.check("missing interpreter")

    def test_missing_modules_and_data(self):
        for path in (*PROFILE["MODULES"][1:], *PROFILE["DATA"]):
            (self.root / path.lstrip("/")).unlink()
        self.check("libWPEInjectedBundle.so", "libgiognutls.so", "ca-certificates.crt",
                   "fonts.conf", "DejaVuSans.ttf", "xkb/rules/evdev")

    def test_prefix_and_real_font_header(self):
        self.put("/usr/lib/" + WPE, image(soname=WPE) + b"/usr/local/libexec/wpe-webkit-2.0")
        self.put("/usr/share/fonts/dejavu/DejaVuSans.ttf", b"broken")
        self.check("embeds /usr/local", "expected TrueType")

    def test_wrong_engine_and_partial_certificate(self):
        self.put("/usr/lib/" + WPE, image(soname="libother.so"))
        self.put("/etc/ssl/certs/ca-certificates.crt", b"-----BEGIN CERTIFICATE-----")
        self.check("expected DT_SONAME", "expected PEM bundle")

    def test_reject_live_root_or_host_path(self):
        for args in [("/",), (self.root, "--host", "/usr/bin/../../outside")]:
            result = subprocess.run([sys.executable, SCRIPT, *args], capture_output=True)
            self.assertEqual(result.returncode, 2)


if __name__ == "__main__":
    unittest.main()
