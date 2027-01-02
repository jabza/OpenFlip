"""Disposable TA-1168 A/B simulation. No device, path or payload inputs."""
import argparse
import csv
from dataclasses import dataclass, replace
from hashlib import sha256
import os
from pathlib import Path
import stat
import struct
import tempfile
import zlib

SECTOR, MIB, CHUNK = 512, 1 << 20, 64 << 10
SECTORS = 7_634_944
DISK_BYTES = SECTORS * SECTOR
MAP = Path(__file__).resolve().parents[1] / 'board/nokia-beatles/ta-1168-22.01.17.02.csv'
TRIALS = 2
MAGIC = b'OFSlot1\0'
HEADER = struct.Struct('<8sQQBBB')
SLOT = struct.Struct('<QII32s32s')
ABSENT = 255
MAX_UINT64 = (1 << 64) - 1


class PowerLoss(Exception):
    """A simulated interruption. Only durable bytes may be used to restart."""


class RecoveryRequired(Exception):
    """No safe automatic selection. Leave independent recovery untouched."""


def require(ok, message):
    if not ok:
        raise ValueError(message)


def partitions():
    result = {}
    end = 34
    with MAP.open(encoding='ascii', newline='') as table:
        for index, row in enumerate(csv.DictReader(table), 1):
            name, start, count = row['name'], int(row['start']), int(row['sectors'])
            require(index == int(row['index']) and name and name not in result
                    and start >= end and count > 0 and start + count <= SECTORS - 33,
                    'Invalid TA-1168 map')
            result[name] = (start * SECTOR, count * SECTOR)
            end = start + count
    require(len(result) == 33 and result['system'] == (234 * MIB, 800 * MIB)
            and result['cache'] == (1034 * MIB, 200 * MIB), 'Unexpected slot geometry')
    return result


PARTITIONS = partitions()
REGIONS = {}
for number in (0, 1):
    REGIONS['root', number] = (PARTITIONS['system'][0] + number * 400 * MIB, 400 * MIB)
    REGIONS['state', number] = (PARTITIONS['cache'][0] + number * MIB, MIB)
    REGIONS['boot', number] = (PARTITIONS['cache'][0] + (2 + number * 99) * MIB, 99 * MIB)


def address(kind, slot, offset, length):
    """Only these six ranges are writable after constructing the fixture."""
    require(type(slot) is int and (kind, slot) in REGIONS, 'Unknown region')
    start, size = REGIONS[kind, slot]
    if kind == 'state':
        size = SECTOR  # the remainder of each independent reserve stays untouched
    require(type(offset) is int and type(length) is int and offset >= 0
            and length > 0 and offset + length <= size, 'Out of bounds')
    return start + offset


def synthetic_gpt():
    """Two valid GPTs with synthetic identifiers and the public sector ranges."""
    entries = bytearray(128 * 128)
    for i, (name, (base, size)) in enumerate(PARTITIONS.items()):
        struct.pack_into('<16s16sQQQ72s', entries, i * 128, b'OpenFlipTestType',
                         (i + 1).to_bytes(16, 'little'), base // SECTOR,
                         (base + size) // SECTOR - 1, 0, name.encode('utf-16le'))

    def header(current, alternate, table):
        raw = bytearray(SECTOR)
        struct.pack_into('<8sIIIIQQQQ16sQIII', raw, 0, b'EFI PART', 0x10000, 92, 0, 0,
                         current, alternate, 34, SECTORS - 34, b'OpenFlipTestDisk',
                         table, 128, 128, zlib.crc32(entries))
        struct.pack_into('<I', raw, 16, zlib.crc32(raw[:92]))
        return raw

    mbr = bytearray(SECTOR)
    mbr[450] = 0xee
    struct.pack_into('<II', mbr, 454, 1, SECTORS - 1)
    mbr[510:] = b'\x55\xaa'
    return (mbr + header(1, SECTORS - 1, 2) + entries,
            entries + header(SECTORS - 1, 1, SECTORS - 33))


class _Disk:
    """Logical byte addresses. Only a newly created temporary file is used."""

    def __init__(self, compact):
        self.file = tempfile.TemporaryFile('w+b')
        require(stat.S_ISREG(os.fstat(self.file.fileno()).st_mode), 'Expected regular temp file')
        self.pages = {} if compact or os.name != 'posix' else None
        if self.pages is None:
            self.file.truncate(DISK_BYTES)  # sparse on Linux, no multi-GiB allocation
        first, last = synthetic_gpt()
        self.guards = [(0, len(first)), (DISK_BYTES - len(last), len(last))]
        self._put(0, first)
        self._put(DISK_BYTES - len(last), last)
        for name, (base, size) in PARTITIONS.items():
            if name in ('system', 'cache'):
                continue
            for position in (base, base + size - SECTOR):
                self.guards.append((position, SECTOR))
                self._put(position, (name + '-fixture').encode().ljust(SECTOR, b'.'))
        self.original = self.snapshot()

    def _parts(self, position, size):
        require(position >= 0 and size > 0 and position + size <= DISK_BYTES, 'Invalid disk span')
        if self.pages is None:
            yield position, size
            return
        # Windows may allocate a large zero-filled file on truncate or seek.
        # Back touched logical pages with consecutive small temporary file pages.
        while size:
            page, offset = divmod(position, CHUNK)
            if page not in self.pages:
                self.pages[page] = len(self.pages) * CHUNK
                self.file.truncate(len(self.pages) * CHUNK)
            n = min(size, CHUNK - offset)
            yield self.pages[page] + offset, n
            size -= n
            position += n

    def read(self, position, size):
        out = bytearray()
        for offset, n in self._parts(position, size):
            self.file.seek(offset)
            out.extend(self.file.read(n))
        require(len(out) == size, 'Short read')
        return bytes(out)

    def _put(self, position, data):
        for offset, n in self._parts(position, len(data)):
            self.file.seek(offset)
            require(self.file.write(data[:n]) == n, 'Short write')
            data = data[n:]

    def write(self, kind, slot, offset, data):
        self._put(address(kind, slot, offset, len(data)), data)

    def sync(self):
        self.file.flush()
        os.fsync(self.file.fileno())

    def snapshot(self):
        return tuple(self.read(start, length) for start, length in self.guards)


@dataclass(frozen=True)
class State:
    generation: int
    highest: int
    confirmed: int
    pending: int
    remaining: int
    slots: tuple

    def encode(self):
        body = HEADER.pack(MAGIC, self.generation, self.highest, self.confirmed,
                           self.pending, self.remaining)
        for entry in self.slots:
            body += SLOT.pack(*entry) if entry else bytes(SLOT.size)
        body = body.ljust(SECTOR - 4, b'\0')
        return body + struct.pack('<I', zlib.crc32(body))

    @classmethod
    def decode(cls, raw):
        require(len(raw) == SECTOR and zlib.crc32(raw[:-4]) == int.from_bytes(raw[-4:], 'little'),
                'Bad state CRC')
        magic, gen, highest, good, pending, left = HEADER.unpack_from(raw)
        require(magic == MAGIC and gen and good in (0, 1)
                and pending in (ABSENT, 1 - good) and left <= TRIALS, 'Invalid state')
        slots = []
        for i in (0, 1):
            entry = SLOT.unpack_from(raw, HEADER.size + i * SLOT.size)
            if entry[0]:
                require(entry[0] <= highest and 8 <= entry[1] <= REGIONS['boot', i][1]
                        and 4 <= entry[2] <= REGIONS['root', i][1], 'Invalid slot metadata')
            slots.append(entry if entry[0] else None)
        require(slots[good] and ((pending == ABSENT and left == 0) or
                (pending != ABSENT and slots[pending] and slots[pending][0] == highest
                 and highest > slots[good][0])), 'Inconsistent state')
        state = cls(gen, highest, good, pending, left, tuple(slots))
        require(state.encode() == raw, 'Noncanonical state')
        return state


@dataclass(frozen=True)
class Boot:
    slot: int
    release: int
    generation: int
    trial: bool


class SlotStore:
    """Host model. The only writable target is a new disposable simulation."""

    def __init__(self, *, compact=False):
        self._disk = _Disk(compact)
        self._running = None
        first = self._payload(0, 1, 8303, 131219, None)
        self._publish(State(1, 1, 0, ABSENT, 0, (first, None)), 'seed', None)

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        try:
            require(self._disk.snapshot() == self._disk.original, 'Protected area changed')
        finally:
            self._disk.file.close()

    def _records(self):
        for i in (0, 1):
            raw = self._disk.read(address('state', i, 0, SECTOR), SECTOR)
            try:
                yield State.decode(raw)
            except ValueError:
                yield None

    def state(self):
        versions = [s for s in self._records() if s]
        if not versions:
            raise RecoveryRequired('No valid boot records')
        latest = max(versions, key=lambda s: s.generation)
        if any(s.generation == latest.generation and s != latest for s in versions):
            raise RecoveryRequired('Conflicting boot records')
        return latest

    def _publish(self, state, phase, cut):
        require(0 < state.generation <= MAX_UINT64, 'State generation exhausted')
        raw = state.encode()
        State.decode(raw)
        records = list(self._records())
        # Retain the newest valid copy until its replacement is durable.
        order = sorted((0, 1), key=lambda i: records[i].generation if records[i] else 0)
        for i, label in zip(order, ('first', 'mirror')):
            self._write('state', i, 0, raw, f'{phase}.{label}', cut)
            require(self._disk.read(address('state', i, 0, SECTOR), SECTOR) == raw,
                    'State readback mismatch')

    def _write(self, kind, slot, offset, data, phase, cut):
        torn = cut == phase + '.torn'
        fragment = data[:len(data)//2] if torn else data
        if fragment:
            self._disk.write(kind, slot, offset, fragment)
        self._disk.sync()
        if torn or cut == phase:
            self._running = None
            raise PowerLoss(cut)

    def _payload(self, slot, release, boot_size, root_size, cut):
        entries = [('boot', boot_size, b'ANDROID!'), ('root', root_size, b'hsqs')]
        for kind, size, magic in entries:
            address(kind, slot, 0, size)
            require(size >= len(magic), 'Payload too small')
        hashes = []
        for kind, size, magic in entries:
            # Synthetic, non-bootable test bytes. No firmware or filesystem inputs.
            digest = sha256()
            block = release.to_bytes(8, 'little') * (CHUNK // 8)
            for pos in range(0, size, CHUNK):
                data = block[:min(size - pos, CHUNK)]
                if pos == 0:
                    data = magic + data[len(magic):]
                digest.update(data)
                if pos + len(data) == size:
                    self._write(kind, slot, pos, data, kind, cut)
                else:
                    self._disk.write(kind, slot, pos, data)
            hashes.append(digest.digest())
        entry = (release, boot_size, root_size, *hashes)
        require(self._valid(slot, entry), 'Staging readback failed')
        return entry

    def _valid(self, slot, entry):
        for kind, length, expected in zip(('boot', 'root'), entry[1:3], entry[3:]):
            pos = address(kind, slot, 0, length)
            digest = sha256()
            for offset in range(0, length, CHUNK):
                digest.update(self._disk.read(pos + offset, min(CHUNK, length - offset)))
            if digest.digest() != expected:
                return False
        return True

    def install(self, release, *, boot_size=8303, root_size=131219, cut=None):
        s = self.state()
        require(type(release) is int and s.pending == ABSENT and s.highest < release <= MAX_UINT64,
                'Pending trial or stale release')
        # Leave room for scheduling, both attempts and confirmation or rollback.
        require(s.generation <= MAX_UINT64 - TRIALS - 2, 'State generation exhausted')
        if not self._valid(s.confirmed, s.slots[s.confirmed]):
            raise RecoveryRequired('Confirmed pair damaged')
        target = 1 - s.confirmed
        slots = list(s.slots)
        slots[target] = self._payload(target, release, boot_size, root_size, cut)
        self._publish(State(s.generation + 1, release, s.confirmed, target,
                            TRIALS, tuple(slots)), 'schedule', cut)

    def boot(self, *, cut=None):
        self._running = None
        s = self.state()
        if not self._valid(s.confirmed, s.slots[s.confirmed]):
            raise RecoveryRequired('Confirmed pair damaged')
        slot = s.confirmed
        if s.pending != ABSENT:
            s = replace(s, generation=s.generation + 1)
            if s.remaining and self._valid(s.pending, s.slots[s.pending]):
                slot = s.pending
                s = replace(s, remaining=s.remaining - 1)
                self._publish(s, 'attempt', cut)
            else:
                s = replace(s, pending=ABSENT, remaining=0)
                self._publish(s, 'rollback', cut)
        self._running = Boot(slot, s.slots[slot][0], s.generation, slot != s.confirmed)
        return self._running

    def confirm(self, token, *, healthy, cut=None):
        s = self.state()
        require(healthy is True and token is self._running and token and token.trial
                and token.generation == s.generation and token.slot == s.pending,
                'Confirmation requires the current healthy trial')
        require(self._valid(s.pending, s.slots[s.pending]), 'Trial data damaged')
        self._publish(replace(s, generation=s.generation + 1, confirmed=s.pending,
                              pending=ABSENT, remaining=0), 'confirm', cut)
        self._running = None

    def corrupt(self, kind, slot, offset=0):
        """Inject one flipped bit, confined to the simulated slot regions."""
        pos = address(kind, slot, offset, 1)
        self._disk.write(kind, slot, offset, bytes([self._disk.read(pos, 1)[0] ^ 1]))
        self._disk.sync()


def main():
    argparse.ArgumentParser(description=__doc__).parse_args()
    with SlotStore() as store:
        require(store.boot().slot == 0, 'Initial boot failed')
        try:
            store.install(2, cut='root.torn')
        except PowerLoss:
            require(store.boot().slot == 0, 'Incomplete update selected')
        store.install(2)
        require([store.boot().slot for _ in range(3)] == [1, 1, 0], 'Rollback failed')
        store.install(3)
        store.corrupt('boot', 1)
        require(store.boot().slot == 0, 'Damaged pair selected')
        store.install(4)
        store.confirm(store.boot(), healthy=True)
        store.corrupt('state', 0)
        require(store.boot().release == 4, 'Confirmed release lost')
    print('OPENFLIP_SLOT_SIM_OK torn update, two trials, rollback, corruption, confirmation, GPT intact')


if __name__ == '__main__':
    main()
