#!/usr/bin/env python3
"""Build the phone's initramfs.gz: one static program, /init, and the setup of both screens.

usage: python3 scripts/handset-initramfs.py --config KERNEL/.config --panels WORK/phone --out initramfs.gz

The handset kernel has every driver built in that is needed before the system
is mounted, so there are no modules in here. The kernel's .config is checked
for that. The screen driver asks for its setup, 149 bytes, before there is a
system, so without these two files the phone would stay dark. e2fsck and mke2fs come from the mounted, checked system. See
docs/boot.md. No device access.
"""
import argparse
import gzip
from hashlib import sha256
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
BUILT_IN = (
    'BLK_DEV_INITRD', 'RD_GZIP', 'DEVTMPFS', 'TMPFS', 'PRINTK', 'POSIX_TIMERS',
    'DRM_PANEL_MIPI_DBI', 'FW_LOADER', 'MMC_BLOCK', 'MMC_SDHCI_MSM', 'EFI_PARTITION', 'BLK_DEV_DM', 'DM_VERITY', 'SQUASHFS', 'SQUASHFS_ZSTD', 'SQUASHFS_LZ4', 'EXT4_FS',
    # A test system over USB.
    'USB_CHIPIDEA_UDC', 'USB_CHIPIDEA_MSM', 'PHY_QCOM_USB_HS', 'USB_CONFIGFS', 'USB_CONFIGFS_ACM', 'MEMFD_CREATE',
    'BLK_DEV_LOOP', 'CRYPTO_USER_API_HASH', 'CRYPTO_SHA256',
)
PANELS = ('nokia,beatles-gc9305-panel.bin', 'nokia,beatles-gc9305-ext-panel.bin')
FLAGS = ('-std=c11', '-D_FILE_OFFSET_BITS=64', '-Wall', '-Wextra', '-Werror', '-Os', '-static', '-s',
         '-mcpu=cortex-a7', '-mfloat-abi=hard', '-mfpu=neon-vfpv4')


def panels(folder):
    pins = dict(reversed(line.split()) for line in (ROOT / 'board/nokia-beatles/inputs.sha256').read_text().splitlines())
    files = {}
    for name in PANELS:
        data = (folder / name).read_bytes()
        if sha256(data).hexdigest() != pins[name]:
            raise SystemExit(f'Wrong screen setup {folder / name}')
        files[f'lib/firmware/{name}'] = data
    return files


def check_config(text):
    missing = [name for name in BUILT_IN if not re.search(rf'^CONFIG_{name}=y$', text, re.M)]
    if missing:
        raise SystemExit('Not built into the kernel: ' + ', '.join(missing))


def compile_init(output, build_time, slot=ROOT / 'native/boot', compiler='arm-linux-gnueabihf-gcc'):
    boot = ROOT / 'native/boot'
    subprocess.run([*compiler.split(), *FLAGS, f'-DOPENFLIP_BUILD_TIME={build_time}', '-I', boot, '-I', slot,
                    boot / 'early.c', slot / 'slot-root.c', '-o', output], check=True)


def cpio(entries):
    """newc archive of (name, mode, device major and minor, data), all owned by root, all from 1970."""
    out = bytearray()
    for inode, (name, mode, device, data) in enumerate((*entries, ('TRAILER!!!', 0, (0, 0), b'')), 1):
        fields = (inode, mode, 0, 0, 1, 0, len(data), 0, 0, *device, len(name) + 1, 0)
        out += b'070701' + b''.join(b'%08x' % field for field in fields) + name.encode() + b'\0'
        out += bytes(-len(out) % 4) + data
        out += bytes(-len(out) % 4)
    return bytes(out)


def archive(files):
    """files: name to contents. The kernel opens /dev/console before /init can mount anything."""
    folders = {'dev', 'proc', 'root', 'sys'} | {str(path) for name in files for path in Path(name).parents}
    entries = [(name, 0o40755, (0, 0), b'') for name in sorted(folders - {'.'})]
    entries.append(('dev/console', 0o20600, (5, 1), b''))
    entries += [(name, 0o100644 if '/firmware/' in name else 0o100755, (0, 0), data) for name, data in files.items()]
    return gzip.compress(cpio(entries), 9, mtime=0)


def build_epoch():
    """The commit's time, so that the same commit gives the same bytes."""
    if 'SOURCE_DATE_EPOCH' in os.environ:
        return int(os.environ['SOURCE_DATE_EPOCH'])
    found = subprocess.run(['git', '-C', ROOT, 'log', '-1', '--format=%ct'], capture_output=True, text=True)
    return int(found.stdout) if found.returncode == 0 else int(time.time())


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--config', type=Path, required=True, help="the handset kernel's .config")
    parser.add_argument('--panels', type=Path, required=True, help='where scripts/phone-sources.py put the screen setup')
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--slot-source', type=Path, default=ROOT / 'native/boot', help='where slot-root.c is')
    parser.add_argument('--time', type=int, default=None, help='earliest time the phone accepts, seconds since 1970')
    args = parser.parse_args()
    check_config(args.config.read_text())
    with tempfile.TemporaryDirectory() as scratch:
        init = Path(scratch) / 'init'
        compile_init(init, build_epoch() if args.time is None else args.time, args.slot_source,
                     os.environ.get('CROSS_COMPILE', 'arm-linux-gnueabihf-') + 'gcc')
        data = archive({'init': init.read_bytes(), **panels(args.panels)})
    args.out.write_bytes(data)
    print(f'OPENFLIP_INITRAMFS_OK {len(data)} bytes')


if __name__ == '__main__':
    main()
