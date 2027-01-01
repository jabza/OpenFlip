"""Receive the TA-1168's fixed firmware set over local USB. Never writes the phone.

Verification is offline by default. --copy starts a dedicated RAM image and
makes two reads. The first stays private, the second is compared in memory.
"""
import argparse
import hashlib
from pathlib import Path
import re
import runpy
import shutil
import stat
import sys
import tempfile
import time
import zlib

ROOT = Path(__file__).resolve().parents[1]
PRIVATE = ROOT / 'private'
BUILD = ROOT / 'out/nokia-beatles/firmware'
backup = runpy.run_path(str(ROOT / 'scripts/verify-phone-backup.py'))
# Keep this order in sync with the separate read-only ARM image. Never accept
# a partition name, size, offset or output filename supplied by the device.
SCOPE = {
    2: 'tunning', 3: 'modemst1', 4: 'modemst2', 5: 'fsc',
    7: 'sbl1', 8: 'sbl1bak', 9: 'aboot', 10: 'abootbak',
    11: 'rpm', 12: 'rpmbak', 13: 'tz', 14: 'tzbak',
    17: 'splash', 21: 'hwcfg', 22: 'modem', 24: 'DDR', 25: 'fsg',
    27: 'boot', 28: 'recovery', 29: 'persist', 32: 'oem', 30: 'system'
}


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def plan():
    table = {i: (name, n * 512) for i, name, _, n in backup['stock_layout']()}
    require(len(table) == 33 and all(table[i][0] == name for i, name in SCOPE.items()),
            'Unexpected TA-1168 firmware map')
    return [(i, *table[i]) for i in SCOPE]


def digest(path, length):
    info = path.lstat()
    require(stat.S_ISREG(info.st_mode) and info.st_size == length, 'Wrong file size or type')
    with path.open('rb') as file:
        return hashlib.file_digest(file, 'sha256').hexdigest()


def manifest(entries):
    return ''.join(f'{sha}  {name}.bin\n' for name, sha in entries.items())


def verify(folder, parts):
    expected = {name: digest(folder / (name + '.bin'), n) for _, name, n in parts}
    require((folder / 'SHA256SUMS').read_text('ascii') == manifest(expected), 'Firmware checksum mismatch')
    return expected


def receive(port, folder, parts, token):
    require(re.fullmatch(b'[0-9a-f]{32}', token), 'Invalid RAM image token')
    require(port.write(b'OF2 ' + token) == 36, 'Incomplete handshake')

    def check(line):
        require(port.read(len(line)) == line, 'Unexpected USB framing or timeout')

    check(b'OF2 READY\n')
    first = {}
    for attempt in (1, 2):
        for index, name, size in parts:
            check(f'OF2 {attempt} {index} {size}\n'.encode('ascii'))
            sha = hashlib.sha256()
            path = folder / (name + '.bin')
            with path.open('xb' if attempt == 1 else 'rb') as file:
                remaining = size
                while remaining:
                    count = min(remaining, 65536)
                    checksum = port.read(4)
                    data = port.read(count)
                    offset = size - remaining
                    require(len(data) == count, f'Short USB frame on {name} at {offset}')
                    require(checksum == zlib.crc32(data).to_bytes(4, 'little'),
                            f'USB frame checksum mismatch on {name} at {offset}')
                    if attempt == 1:
                        require(file.write(data) == count, 'Incomplete local write')
                    else:
                        require(file.read(count) == data, f'Independent reads disagree on {name} at {offset}')
                    sha.update(data)
                    remaining -= count
                    require(port.write(b'+') == 1, 'Frame acknowledgement failed')
                    if size > 128 << 20 and remaining % (128 << 20) == 0 and remaining:
                        print(f'  {remaining >> 20} MiB left in {name}', flush=True)
            if attempt == 1:
                first[name] = sha.hexdigest()
            else:
                require(sha.hexdigest() == first[name], 'Second checksum mismatch')
            print(f'Pass {attempt}: {name} ({size:,} bytes)', flush=True)
    check(b'OF2 DONE\n')
    require(port.write(b'!') == 1, 'USB acknowledgement failed')
    with (folder / 'SHA256SUMS').open('x', encoding='ascii', newline='\n') as output:
        output.write(manifest(first))
    require(verify(folder, parts) == first, 'Final disk check failed')


def compare_original(original, folder, parts):
    actual = verify(folder, parts)
    for index, name, size in parts:
        if index in (3, 4, 5, 25, 28, 29):
            same = actual[name] == digest(original / (name + '.bin'), size)
            print(name, 'matches original' if same else 'has changed, keep both snapshots')


def capture(original, parts):
    from ram_fastboot import run_loader
    sys.path.insert(0, str(ROOT / 'out/native-edl/.python'))
    import serial
    from serial.tools import list_ports
    boot = runpy.run_path(str(ROOT / 'scripts/boot-ram.py'))
    image = (BUILD / boot['IMAGE']).read_bytes()
    boot['validate'](image, (BUILD / 'SHA256SUMS').read_text('ascii'))
    token = (BUILD / 'copy-token').read_bytes().strip()
    require(re.fullmatch(b'[0-9a-f]{32}', token), 'Missing build token')
    require(PRIVATE.resolve() == PRIVATE, 'Use the local private directory')
    require(shutil.disk_usage(PRIVATE).free > sum(n for _, _, n in parts) + (256 << 20),
            'Insufficient private storage')

    def gadgets():
        return [p.device for p in list_ports.comports() if (p.vid, p.pid) == (0x1d6b, 0x0104)]

    require(not gadgets(), 'An existing ACM gadget is connected')
    folder = Path(tempfile.mkdtemp(prefix='ta1168-firmware-', dir=PRIVATE))
    print('Private destination', folder.name, flush=True)
    run_loader(image, check_split=True)
    deadline = time.monotonic() + 60
    while time.monotonic() < deadline:
        ports = gadgets()
        if ports:
            require(len(ports) == 1, 'Ambiguous ACM device')
            time.sleep(2.5)
            with serial.Serial(ports[0], 115200, timeout=15, write_timeout=3) as port:
                if sys.platform == 'win32':
                    port.set_buffer_size(rx_size=1024 * 1024, tx_size=4096)
                receive(port, folder, parts, token)
            compare_original(original, folder, parts)
            print('OPENFLIP_FIRMWARE_VERIFIED two reads, local SHA-256 and size checks passed')
            return
        time.sleep(0.25)
    raise TimeoutError('No RAM copy port')


if __name__ == '__main__':
    args = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    args.add_argument('original', type=Path, help='private original recovery folder')
    mode = args.add_mutually_exclusive_group()
    mode.add_argument('--copy', action='store_true', help='boot a temporary copy image over USB')
    mode.add_argument('--verify', type=Path, help='offline firmware folder recheck')
    options = args.parse_args()
    backup['verify_recovery'](options.original)
    parts = plan()
    print(f'Checked original backup. Firmware set {len(parts)} partitions, {sum(n for _,_,n in parts):,} bytes.')
    if options.copy:
        capture(options.original, parts)
    elif options.verify:
        compare_original(options.original, options.verify, parts)
        print('OPENFLIP_FIRMWARE_LOCAL_OK')
