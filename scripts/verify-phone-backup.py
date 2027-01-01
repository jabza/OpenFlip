"""Verify a TA-1168 recovery folder or full user-area dump offline.

verify-phone-backup.py --recovery-dir DIRECTORY
verify-phone-backup.py IMAGE [SECOND_IMAGE]

Two separate files permit a byte-for-byte digest comparison. Only the person
capturing them can establish that they came from independent reads. This does
not check other eMMC hardware regions, authenticity or the ability to restore.
"""
import csv
import hashlib
import os
from pathlib import Path
import stat
import struct
import sys
import zlib

SECTOR = 512
SECTORS = 7_634_944
HEADER = struct.Struct("<8sIIIIQQQQ16sQIII")
ENTRY = struct.Struct("<16s16sQQQ72s")
REQUIRED = {
    3: "modemst1", 4: "modemst2", 5: "fsc", 22: "modem", 23: "devinfo",
    25: "fsg", 27: "boot", 28: "recovery", 29: "persist", 30: "system",
    31: "cache", 33: "userdata",
}
SIZE_KIB = {"boot": 25552, "recovery": 25600, "system": 819200, "cache": 204800}


class InvalidBackup(Exception):
    """Only fixed, non-sensitive diagnostics may reach the terminal."""


def require(ok, message):
    if not ok:
        raise InvalidBackup(message)


def read_at(image, lba, length):
    image.seek(lba * SECTOR)
    data = image.read(length)
    require(len(data) == length, "Incomplete GPT read.")
    return data


def read_gpt(image, lba, peer):
    sector = read_at(image, lba, SECTOR)
    (magic, revision, size, crc, reserved, current, alternate, first, last, guid,
     table, count, stride, table_crc) = HEADER.unpack_from(sector)
    require(magic == b"EFI PART" and revision == 0x10000 and reserved == 0
            and HEADER.size <= size <= SECTOR, "Invalid GPT header.")
    require(zlib.crc32(sector[:16] + bytes(4) + sector[20:size]) == crc,
            "GPT header CRC mismatch.")
    require((current, alternate) == (lba, peer) and guid != bytes(16)
            and 1 < first <= last < SECTORS - 1, "Invalid GPT geometry.")

    length = count * stride
    # Bound the memory used even if a corrupt header advertises a huge table.
    require(stride >= ENTRY.size and stride & (stride - 1) == 0
            and count >= max(REQUIRED) and length <= 16 * 1024 * 1024,
            "Invalid GPT entry layout.")
    stop = table + (length + SECTOR - 1) // SECTOR
    lower, upper = (2, first) if lba == 1 else (last + 1, SECTORS - 1)
    require(lower <= table < stop <= upper, "GPT table outside reserved area.")
    entries = read_at(image, table, length)
    require(zlib.crc32(entries) == table_crc, "GPT entry CRC mismatch.")
    return first, last, guid, stride, entries, sector[HEADER.size:size]


def check_gpt(image):
    primary = read_gpt(image, 1, SECTORS - 1)
    require(primary == read_gpt(image, SECTORS - 1, 1), "GPT copies disagree.")
    first, last, _, stride, entries, _ = primary
    names, ids, extents, layout = {}, set(), [], []
    for index, offset in enumerate(range(0, len(entries), stride), 1):
        kind, uid, start, end, _, raw = ENTRY.unpack_from(entries, offset)
        if kind == bytes(16):
            continue
        try:
            name = raw.decode("utf-16-le").split("\0", 1)[0]
        except UnicodeDecodeError:
            raise InvalidBackup("Malformed GPT name.") from None
        require(uid != bytes(16) and uid not in ids, "Invalid or duplicate partition identifier.")
        require(name and name.casefold() not in names, "Invalid or duplicate partition name.")
        require(first <= start <= end <= last, "Partition outside usable range.")
        ids.add(uid)
        names[name.casefold()] = index
        layout.append((index, name, start, end - start + 1))
        extents.append((start, end))
        if name.casefold() in SIZE_KIB:
            require((end - start + 1) * SECTOR == SIZE_KIB[name.casefold()] * 1024,
                    "Unexpected TA-1168 partition size.")
    require(all(names.get(name) == index for index, name in REQUIRED.items()),
            "Missing or misplaced TA-1168 partition.")
    extents.sort()
    require(all(a[1] < b[0] for a, b in zip(extents, extents[1:])), "Overlapping partitions.")
    return layout


def stock_layout():
    path = Path(__file__).resolve().parents[1] / "board/nokia-beatles/ta-1168-22.01.17.02.csv"
    with path.open(newline="") as stream:
        return [(int(row["index"]), row["name"], int(row["start"]), int(row["sectors"]))
                for row in csv.DictReader(stream)]


def recovery_ranges(image):
    """Map only the agreed recovery set after matching both GPTs to this handset."""
    layout = check_gpt(image)
    require(layout == stock_layout(), "GPT differs from the measured TA-1168 layout.")
    keep = {"boot", "recovery", "devinfo", "persist", "modemst1", "modemst2", "fsg", "fsc"}
    ranges = [(name, start, sectors) for _, name, start, sectors in layout if name in keep]
    require(len(ranges) == len(keep), "Incomplete recovery map.")
    return [("primary-gpt", 0, 34), ("secondary-gpt", SECTORS - 33, 33), *ranges]


class TableCopies:
    """Expose just the first 34 and last 33 sectors to the same GPT parser."""
    def __init__(self, folder):
        self.first = folder / "primary-gpt.bin"
        self.last = folder / "secondary-gpt.bin"

    def seek(self, offset):
        self.offset = offset

    def read(self, length):
        for path, start, count in ((self.first, 0, 34), (self.last, SECTORS - 33, 33)):
            relative = self.offset - start * SECTOR
            if 0 <= relative and relative + length <= count * SECTOR:
                require(stat.S_ISREG(path.lstat().st_mode), "Expected regular GPT file.")
                with path.open("rb") as f:
                    f.seek(relative)
                    return f.read(length)
        raise InvalidBackup("GPT outside the recovery copy.")


def verify_recovery(folder):
    ranges = recovery_ranges(TableCopies(folder))
    expected = []
    for name, _, sectors in ranges:
        path = folder / (name + ".bin")
        info = path.lstat()
        require(stat.S_ISREG(info.st_mode) and info.st_size == sectors * SECTOR,
                "Unexpected recovery file size or type.")
        with path.open("rb") as f:
            checksum = hashlib.file_digest(f, "sha256").hexdigest()
        expected.append(f"{checksum}  {path.name}")
    manifest = folder / "SHA256SUMS"
    info = manifest.lstat()
    require(stat.S_ISREG(info.st_mode) and info.st_size < 4096, "Invalid recovery manifest.")
    require(manifest.read_text(encoding="ascii").splitlines() == expected,
            "Recovery manifest mismatch.")


def digest(image):
    image.seek(0)
    sha = hashlib.sha256()
    for block in iter(lambda: image.read(1024 * 1024), b""):
        sha.update(block)
    require(image.tell() == SECTORS * SECTOR, "Incomplete image read.")
    return sha.digest()


def verify(paths):
    stamps = []
    digests = []
    for path in paths:
        original = os.stat(path, follow_symlinks=False)
        require(stat.S_ISREG(original.st_mode), "Only regular backup files are accepted.")
        require(original.st_size == SECTORS * SECTOR, "Unexpected TA-1168 image length.")
        require(not any(os.path.samestat(s, original) for s in stamps),
                "Supply two distinct files from independent reads.")
        with open(path, "rb") as image:
            require(os.path.samestat(original, os.fstat(image.fileno())), "Image changed during open.")
            check_gpt(image)
            if len(paths) == 2:
                digests.append(digest(image))
        stamps.append(original)
    for path, before in zip(paths, stamps):
        after = os.stat(path, follow_symlinks=False)
        require(os.path.samestat(before, after) and before.st_size == after.st_size
                and before.st_mtime_ns == after.st_mtime_ns, "Image changed during verification.")
    if digests:
        require(digests[0] == digests[1], "Full image digests differ.")


def main(paths):
    if len(paths) not in (1, 2):
        print(__doc__.splitlines()[0], file=sys.stderr)
        return 2
    try:
        if paths[0] == "--recovery-dir":
            require(len(paths) == 2, "Expected recovery folder.")
            verify_recovery(Path(paths[1]))
            print("Both GPTs, all 33 partition boundaries and ten recovery checksums verified.")
            return 0
        verify(paths)
    except InvalidBackup as exc:
        print(str(exc), file=sys.stderr)
        return 1
    except (OSError, ValueError):
        print("Unable to read backup file.", file=sys.stderr)
        return 1
    print("TA-1168 image length, both GPT copies and required partitions verified.")
    print("Full SHA-256 digests match." if len(paths) == 2 else "No second image for payload comparison.")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
