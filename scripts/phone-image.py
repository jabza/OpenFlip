"""Build a temporary Android v0 container for an authorised ARM Linux loader.
This is a RAM handoff test, not a stock firmware image.

With --handset SET DEST it takes the folder that `handset-root.py set --test`
made, and copies the system beside the image.
"""
import csv
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys

boot_probe = sys.argv[1:2] == ['--boot-probe']
handset = sys.argv[1:2] == ['--handset']
if handset:
    source, dest = map(Path, sys.argv[2:])
    ram = source / 'initramfs.gz'
else:
    source, ram, dest = map(Path, sys.argv[2:] if boot_probe else sys.argv[1:])
kernel = (source / ('zImage' if handset else 'vmlinuz')).read_bytes()
dtb = source / ('board.dtb' if handset else 'qcom-msm8905-nokia-beatles.dtb')
tree = dtb.read_bytes()
initrd = ram.read_bytes()
page = 2048
cmdline = b'quiet splash rdinit=/init ro loglevel=3 vt.global_cursor_default=0'
# A persistent diagnostic must not reboot in a loop on a kernel panic.
cmdline += b' panic=0' if boot_probe else b' panic=10'
if handset:
    cmdline = json.loads((source / 'build.json').read_text())['cmdline'].encode('ascii')
# The original header's ramdisk and tags locations overlap this larger kernel.
# A loader may relocate the components. Its final placement needs checking too.
ram_base = 0x80000000
kernel_addr = ram_base + 0x8000
dt_addr = ram_base + 48 * 1024**2
ramdisk_addr = ram_base + 64 * 1024**2


def require(ok, message):
    if not ok:
        sys.exit(message)


require(len(cmdline) < 512 and (not handset or b' openflip.ram=' in cmdline), 'Wrong kernel command line')


def prop(node, key, expected, fmt='x'):
    value = subprocess.check_output(['fdtget', '-t', fmt, dtb, node, key], text=True).strip()
    require(value == expected, f'Wrong device tree {node} {key}: {value}')


def pad(blob):
    return blob + bytes(-len(blob) % page)


prop('/', 'model', 'Nokia 2720 Flip', 's')
prop('/', 'compatible', 'nokia,beatles nokia,argon qcom,msm8905 qcom,msm8909', 's')
prop('/', 'qcom,msm-id', '14b 0')
prop('/', 'qcom,board-id', '1000b 100')
prop('/', 'qcom,pmic-id', '1000d 0 0 0')
prop('/memory@80000000', 'reg', '80000000 20000000')
for index in range(4):
    cpu = f'/cpus/cpu@{index}'
    prop(cpu, 'device_type', '63 70 75 0', 'bx')
    prop(cpu, 'reg', str(index))
    if index >= 2:
        prop(cpu, 'status', 'fail', 's')
    else:
        properties = subprocess.check_output(['fdtget', '-p', dtb, cpu], text=True)
        if 'status' in properties.split():
            prop(cpu, 'status', 'okay', 's')
require(struct.unpack_from('<I', kernel, 0x24)[0] == 0x016f2818, 'Missing ARM zImage magic')
require(struct.unpack_from('<I', kernel, 0x2c)[0] == len(kernel), 'Invalid DTB append offset')
require(struct.unpack_from('>II', tree, 0) == (0xd00dfeed, len(tree)), 'Truncated DTB')
require(initrd.startswith(b'\x1f\x8b'), 'Expected compressed cpio')
payload = kernel + tree
# Check the expanded ARM Image including BSS, not just the zImage on disk.
# The pinned kernel uses CONFIG_AUTO_ZRELADDR and a 3G/1G virtual split.
symbols = {}
for line in (source / 'System.map').read_text().splitlines():
    fields = line.split()
    if len(fields) == 3 and fields[2] in ('_text', '_end'):
        symbols[fields[2]] = int(fields[0], 16)
require(symbols.get('_text') == 0xc0008000 and symbols.get('_end', 0) > symbols['_text'],
        'Unexpected kernel memory map')
runtime_end = kernel_addr + symbols['_end'] - symbols['_text']
# Leave space for relocation of the compressed kernel above its output.
require(runtime_end + len(pad(payload)) <= dt_addr, 'Kernel overlaps device tree')
require(dt_addr + len(pad(tree)) <= ramdisk_addr, 'Device tree overlaps ramdisk')
reserved = subprocess.check_output(['fdtget', '-l', dtb, '/reserved-memory'], text=True)
# A region without a fixed place starts somewhere in its alloc-ranges.
def lowest(node):
    path = '/reserved-memory/' + node
    names = subprocess.check_output(['fdtget', '-p', dtb, path], text=True).split()
    return int(subprocess.check_output(['fdtget', '-t', 'x', dtb, path, 'reg' if 'reg' in names else 'alloc-ranges'],
                                       text=True).split()[0], 16)


first_reserved = min(map(lowest, reserved.split()))
require(ramdisk_addr + len(pad(initrd)) <= first_reserved, 'Ramdisk reaches reserved RAM')
header = bytearray(page)
struct.pack_into('<8s10I16s', header, 0, b'ANDROID!', len(payload), kernel_addr,
                 len(initrd), ramdisk_addr, 0, 0, dt_addr, page, 0, 0, b'nokia-beatles')
header[64:64+len(cmdline)] = cmdline
# v0 boot header ID. This legacy checksum is not a signature.
identifier = hashlib.sha1(usedforsecurity=False)
for part in (payload, initrd, b''):
    identifier.update(part)
    identifier.update(struct.pack('<I', len(part)))
header[576:596] = identifier.digest()
image = header + pad(payload) + pad(initrd)
layout = Path(__file__).resolve().parents[1] / 'board/nokia-beatles/ta-1168-22.01.17.02.csv'
with layout.open(newline='') as stream:
    parts = list(csv.DictReader(stream))
require(len(parts) == 33 and len({row['name'] for row in parts}) == 33, 'Invalid partition count')
end = 34
for index, row in enumerate(parts, 1):
    start, sectors = int(row['start']), int(row['sectors'])
    require(int(row['index']) == index and start >= end and sectors > 0, 'Invalid partition layout')
    end = start + sectors
require(end == 7634944 - 33, 'Unexpected secondary GPT boundary')
require(parts[26]['name'] == 'boot' and parts[27]['name'] == 'recovery', 'Unexpected boot layout')
# lk2nd presents the region after its own 512 KiB as the boot partition.
limit = 512 * int(parts[26]['sectors']) - 512 * 1024
require(len(image) <= limit, 'Exceeds the virtual boot partition')
print(f'Virtual boot headroom: {limit - len(image)} bytes')
require(image[page+len(kernel):page+len(payload)] == tree, 'DTB placement')
require(image[page+len(pad(payload)):][:len(initrd)] == initrd, 'Ramdisk placement')
dest.mkdir(parents=True, exist_ok=True)
suffix = 'boot-probe' if boot_probe else 'ram-test'
file = dest / f'OpenFlip-nokia-beatles-{suffix}.img'
temp = file.with_suffix('.part')
temp.write_bytes(image)
require(temp.read_bytes() == image, 'Output verification failed')
temp.replace(file)
sha = hashlib.sha256(image).hexdigest()
(dest / 'SHA256SUMS').write_text(f'{sha}  {file.name}\n')
if handset:
    shutil.copyfile(source / 'root.squashfs', dest / 'root.squashfs')
print(f'{file.name}  {len(image)} bytes  SHA256 {sha}')
print(f'RAM layout: kernel through {runtime_end:#x} exclusive, DTB {dt_addr:#x}, initrd {ramdisk_addr:#x}')
print('Check the actual loader handoff. Stock loader compatibility and phone boot remain untested.')
