"""Tests use sparse temporary files only. Run with Python unittest on Linux or WSL."""
import importlib.util
import hashlib
import io
import struct
import tempfile
import unittest
import zlib
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

script = Path(__file__).resolve().parents[1] / "scripts/verify-phone-backup.py"
spec = importlib.util.spec_from_file_location("verify_phone_backup", script)
v = importlib.util.module_from_spec(spec)
spec.loader.exec_module(v)

END = 7_634_943
PARTITIONS = {
    3: ("modemst1", 32), 4: ("modemst2", 32), 5: ("fsc", 32),
    22: ("modem", 32), 23: ("devinfo", 32), 25: ("fsg", 32),
    27: ("boot", 25552), 28: ("recovery", 25600), 29: ("persist", 32),
    30: ("system", 819200), 31: ("cache", 204800), 33: ("userdata", 32),
}


def entries(stock=False):
    data = bytearray(128 * 128)
    start = 2048
    layout = v.stock_layout() if stock else [(i, n, None, k * 2) for i, (n, k) in PARTITIONS.items()]
    for index, name, position, count in layout:
        if position is not None:
            start = position
        end = start + count - 1
        struct.pack_into("<16s16sQQQ72s", data, (index - 1) * 128, b"type",
                         bytes([index]) * 16, start, end, 0, name.encode("utf-16-le"))
        start = end + 1
    return data


def fixture(path, change=None, secondary_only=False, stock=False):
    with path.open("wb") as f:
        for lba, peer, table in [(1, END, 2), (END, 1, END - 32)]:
            data = entries(stock)
            header = bytearray(512)
            struct.pack_into("<8sIIIIQQQQ16sQIII", header, 0, b"EFI PART", 65536,
                             92, 0, 0, lba, peer, 34, END - 33, b"private-disk-id", table, 128, 128, 0)
            if change and (not secondary_only or lba == END):
                change(header, data)
            struct.pack_into("<I", header, 88, zlib.crc32(data))
            struct.pack_into("<I", header, 16, zlib.crc32(header[:92]))
            f.seek(lba * 512)
            f.write(header)
            f.seek(table * 512)
            f.write(data)


def change_entry(index, offset, fmt, value):
    return lambda _, data: struct.pack_into(fmt, data, (index - 1) * 128 + offset, value)


class BackupTest(unittest.TestCase):
    def test_recovery_folder(self):
        fixture(self.a, stock=True)
        folder = self.a.parent
        manifest = []
        with self.a.open("rb") as stream:
            for name, start, count in v.recovery_ranges(stream):
                path = folder / (name + ".bin")
                stream.seek(start * 512)
                with path.open("wb") as f:
                    f.write(stream.read(count * 512))
                with path.open("rb") as f:
                    manifest.append(hashlib.file_digest(f, "sha256").hexdigest() + "  " + path.name)
        (folder / "SHA256SUMS").write_text("\n".join(manifest) + "\n")
        v.verify_recovery(folder)
        with (folder / "persist.bin").open("r+b") as f:
            f.write(b"changed")
        with self.assertRaisesRegex(v.InvalidBackup, "manifest mismatch"):
            v.verify_recovery(folder)

    def test_limited_recovery_list(self):
        fixture(self.a, stock=True)
        with self.a.open("rb") as stream:
            ranges = v.recovery_ranges(stream)
        self.assertEqual({name for name, _, _ in ranges},
                         {"primary-gpt", "secondary-gpt", "boot", "recovery", "devinfo",
                          "persist", "modemst1", "modemst2", "fsg", "fsc"})
        self.assertEqual(sum(n for _, _, n in ranges), 188389)
        fixture(self.a)
        with self.a.open("rb") as stream:
            with self.assertRaisesRegex(v.InvalidBackup, "differs"):
                v.recovery_ranges(stream)

    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.a = Path(directory.name) / "private-filename.raw"
        self.b = Path(directory.name) / "second.raw"

    def test_matching_and_different_full_images(self):
        fixture(self.a)
        fixture(self.b)
        before = self.a.stat().st_mtime_ns
        v.verify([self.a, self.b])
        self.assertEqual(self.a.stat().st_mtime_ns, before)
        with self.b.open("r+b") as f:
            f.seek((END - 40) * 512)
            f.write(b"different")
        with self.assertRaisesRegex(v.InvalidBackup, "digests differ"):
            v.verify([self.a, self.b])

    def test_length_and_distinct_files(self):
        fixture(self.a)
        v.verify([self.a])
        with self.assertRaisesRegex(v.InvalidBackup, "distinct"):
            v.verify([self.a, self.a])
        for size in (3_909_091_327, 3_909_091_329):
            with self.a.open("r+b") as f:
                f.truncate(size)
            with self.assertRaisesRegex(v.InvalidBackup, "length"):
                v.verify([self.a])

    def test_four_checksums(self):
        for lba in (1, 2, END - 32, END):
            with self.subTest(lba=lba):
                fixture(self.a)
                with self.a.open("r+b") as f:
                    f.seek(lba * 512 + 32)
                    f.write(b"\x99")
                with self.assertRaisesRegex(v.InvalidBackup, "CRC"):
                    v.verify([self.a])

    def test_valid_crcs_with_inconsistent_copies(self):
        for change in (change_entry(3, 48, "<Q", 1),
                       lambda header, _: struct.pack_into("<16s", header, 56, b"other-disk-id")):
            fixture(self.a, change, secondary_only=True)
            with self.assertRaisesRegex(v.InvalidBackup, "disagree"):
                v.verify([self.a])

    def test_structural_failures_with_correct_crcs(self):
        for message, change in [
            ("geometry", lambda h, _: struct.pack_into("<Q", h, 32, 0)),
            ("reserved area", lambda h, _: struct.pack_into("<Q", h, 72, 40)),
            ("entry layout", lambda h, _: struct.pack_into("<I", h, 80, 0xffffffff)),
            ("identifier", change_entry(3, 16, "<16s", bytes([4]) * 16)),
            ("name", change_entry(3, 56, "<72s", "modemst2".encode("utf-16-le"))),
            ("usable range", change_entry(3, 32, "<Q", 1)),
            ("usable range", change_entry(33, 40, "<Q", END)),
            ("Overlapping", change_entry(4, 32, "<Q", 2048)),
            ("misplaced", change_entry(3, 0, "<16s", bytes(16))),
            ("misplaced", change_entry(27, 56, "<72s", "other".encode("utf-16-le"))),
            ("size", change_entry(27, 32, "<Q", 2048)),
        ]:
            with self.subTest(message=message):
                fixture(self.a, change)
                with self.assertRaisesRegex(v.InvalidBackup, message):
                    v.verify([self.a])

    def test_diagnostics_do_not_disclose_input(self):
        log = io.StringIO()
        with redirect_stderr(log), redirect_stdout(log):
            self.assertEqual(v.main([self.a]), 1)
            fixture(self.a, change_entry(28, 56, "<72s", "private-label".encode("utf-16-le")))
            self.assertEqual(v.main([self.a]), 1)
            fixture(self.a)
            self.assertEqual(v.main([self.a]), 0)
        self.assertNotIn("private", log.getvalue())


if __name__ == "__main__":
    unittest.main()
