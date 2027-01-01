"""Start a hash-checked, five-minute OpenFlip RAM session via Windows WinUSB.

No flash, erase, reboot or OEM commands. The prototype loader identifies the
TA-1168 board and the inner panel before accepting the Android v0 payload.
"""
import argparse
from hashlib import sha256
import struct
import sys

from ram_fastboot import BOOT_SIZE, OUT, require, run_loader

IMAGE = 'OpenFlip-nokia-beatles-ram-test.img'


def validate(data, manifest):
    require(manifest.strip() == f'{sha256(data).hexdigest()}  {IMAGE}', 'Image checksum mismatch')
    require(2048 < len(data) <= BOOT_SIZE, 'Image length out of range')
    magic, kernel, addr, ram, rd, second, _, dt, page, version = struct.unpack_from('<8s9I', data)
    require((magic, addr, rd, second, dt, page, version) ==
            (b'ANDROID!', 0x80008000, 0x84000000, 0, 0x83000000, 2048, 0),
            'Wrong RAM boot header')
    require(data[48:64].rstrip(b'\0') == b'nokia-beatles', 'Wrong board')
    require(b'rdinit=/init' in data[64:576].split(b'\0')[0].split(), 'Wrong init')
    offset = page + kernel + (-kernel % page)
    require(kernel > 0 and ram > 0 and offset + ram + (-ram % page) == len(data),
            'Truncated payload')
    require(data[offset:offset+2] == b'\x1f\x8b', 'Missing compressed initramfs')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group()
    action.add_argument('--boot', action='store_true', help='send the verified system image to RAM')
    action.add_argument('--check-loader', action='store_true',
                        help='only query the connected diagnostic loader, without sending an image')
    parser.add_argument('--squashfs', action='store_true',
                        help='select the RAM image with a compressed read-only /usr')
    args = parser.parse_args()
    if args.check_loader:
        if args.squashfs:
            parser.error('--check-loader takes no image options')
        version = run_loader()
        print(f'OPENFLIP_LOADER_OK Nokia 2720 Flip, board, panel and boot limit verified ({version})')
        sys.exit(0)
    directory = OUT / 'nokia-beatles' / ('squashfs' if args.squashfs else 'system')
    payload = (directory / IMAGE).read_bytes()
    validate(payload, (directory / 'SHA256SUMS').read_text())
    print(f'Checked {len(payload)} bytes, SHA256 {sha256(payload).hexdigest()}')
    if args.boot:
        run_loader(payload)
        print('RAM boot acknowledged. Verify systemd and screen counters with watch-phone.ps1.')
