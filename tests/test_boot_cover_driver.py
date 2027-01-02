"""Offline RAM profile selection and rejection before any transport call."""
from contextlib import redirect_stderr, redirect_stdout
import gzip
from hashlib import sha256
from importlib.util import module_from_spec, spec_from_file_location
from io import StringIO
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

SCRIPTS = Path(__file__).resolve().parents[1] / "scripts"
spec = spec_from_file_location("boot_ram", SCRIPTS / "boot-ram.py")
boot = module_from_spec(spec)
with patch.object(sys, "path", [str(SCRIPTS), *sys.path]):
    spec.loader.exec_module(boot)

DT = b"stand-in for the pinned merged DT"
KERNEL = (b"Linux version 6.18.71-openflip (test) openflip-cover\0"
          b"nokia,cover-select-gpios\0nokia,cover-reset-gpios\0")
FIRMWARE = {name: b"fixture:" + name for name in boot.COVER_FIRMWARE}
FILES = {**FIRMWARE, b"init": b"6.18.71-openflip\0", b"usr.squashfs": b"hsqs"}


def pad(data, align):
    return data + bytes(-len(data) % align)


def entry(name, data):
    fields = [0] * 13
    fields[6], fields[11] = len(data), len(name) + 1
    header = b"070701" + b"".join(b"%08x" % f for f in fields)
    return pad(header + name + b"\0", 4) + pad(data, 4)


def fixture(kernel=KERNEL, tree=DT, files=FILES):
    blob = bytearray(48) + gzip.compress(kernel, mtime=0)
    struct.pack_into("<III", blob, 36, 0x016f2818, 0, len(blob))
    payload = bytes(blob) + tree
    raw = b"".join(entry(k, v) for k, v in files.items()) + entry(b"TRAILER!!!", b"")
    ram = gzip.compress(raw, mtime=0)
    page = bytearray(2048)
    struct.pack_into("<8s10I16s", page, 0, b"ANDROID!", len(payload), 0x80008000,
                     len(ram), 0x84000000, 0, 0, 0x83000000, 2048, 0, 0, b"nokia-beatles")
    cmd = b"quiet splash rdinit=/init ro loglevel=3 vt.global_cursor_default=0 panic=10"
    page[64:64+len(cmd)] = cmd
    return bytes(page) + pad(payload, 2048) + pad(ram, 2048)


class CoverPreflight(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.out = Path(temp.name)
        self.loader = self.enterContext(patch.object(boot, "run_loader"))
        self.enterContext(patch.multiple(boot, OUT=self.out, COVER_DT=sha256(DT).hexdigest(),
                                         COVER_FIRMWARE={k: sha256(v).hexdigest()
                                                         for k, v in FIRMWARE.items()}))
        self.logs = self.enterContext(redirect_stdout(StringIO()))

    def stage(self, data, profile="cover-driver"):
        folder = self.out / "nokia-beatles" / profile
        folder.mkdir(parents=True, exist_ok=True)
        (folder / boot.IMAGE).write_bytes(data)
        (folder / "SHA256SUMS").write_text(f"{sha256(data).hexdigest()}  {boot.IMAGE}\n")
        return folder

    def test_explicit_profile_is_offline_by_default(self):
        data = fixture()
        self.stage(data)
        boot.main(["--cover-driver"])
        self.assertIn("OPENFLIP_COVER_DRIVER_PREFLIGHT_OK", self.logs.getvalue())
        self.loader.assert_not_called()
        boot.main(["--cover-driver", "--boot"])
        self.loader.assert_called_once_with(data)

    def test_no_abbreviations_or_combined_choices(self):
        for option in ("--check-loader", "--b", "--cover", "--parity", "--inventory"):
            with self.subTest(option=option), redirect_stderr(StringIO()), self.assertRaises(SystemExit):
                boot.main(["--cover-driver", option])
        self.loader.assert_not_called()

    def test_lab_variant_remains_separate(self):
        lab = fixture(kernel=b"lab", tree=b"lab")
        self.stage(lab, "cover")
        boot.main(["--cover"])
        self.assertNotIn("COVER_DRIVER", self.logs.getvalue())
        self.loader.assert_not_called()

    def test_remanifested_mixed_or_lab_images_never_reach_transport(self):
        cases = [fixture(tree=b"lab"), fixture(kernel=b"lab"),
                 fixture(kernel=KERNEL + b"/sys/kernel/debug"),
                 fixture(files={**FILES, b"init": b"6.18.71-openflip\0/sys/kernel/debug"}),
                 fixture(files={**FILES, b"usr.squashfs": b"bad"}),
                 fixture(files={**FILES, next(iter(FIRMWARE)): b"wrong"}),
                 fixture(files={**FILES, b"lib/firmware/other": b"extra"}),
                 fixture(files={**FILES, b"modules/extra.ko": b"extra"}),
                 fixture().replace(b"panic=10", b"panic=00")]
        for i, image in enumerate(cases):
            with self.subTest(case=i), self.assertRaises(ValueError):
                self.stage(image)
                boot.main(["--cover-driver", "--boot"])
        self.loader.assert_not_called()

    def test_lz4(self):
        """The handset kernel's packing, made with `lz4 -l` of a text that repeats itself."""
        packed = bytes.fromhex("02214c18220000003f61626303000ef00a2c20616e64207468656e20736f6d657468696e6720656c7365")
        text = b"abc" * 12 + b", and then something else"
        self.assertEqual(boot.lz4(packed + b"code behind it", 100), text)
        for broken in (packed[:-3], packed[:9], packed.replace(b"\x03\x00", b"\xff\x00"), packed.replace(b"\x03\x00", b"\0\0")):
            with self.assertRaises((ValueError, IndexError)):
                boot.lz4(broken, 100)
        with self.assertRaises(ValueError):
            boot.lz4(packed, 20)

    def test_corrupt_data(self):
        folder = self.stage(fixture())
        (folder / "SHA256SUMS").write_text("")
        with self.assertRaisesRegex(ValueError, "checksum"):
            boot.main(["--cover-driver", "--boot"])
        self.loader.assert_not_called()
        for data in (gzip.compress(b"x" * 9), gzip.compress(b"x")[:-1], b"invalid"):
            with self.assertRaises(ValueError):
                boot.inflate(data, 8)
        with self.assertRaises(ValueError):
            boot.ram_files(entry(b"init", b"1") + entry(b"init", b"2"))


if __name__ == "__main__":
    unittest.main()
