"""Run the decoder's RAM test in QEMU with the kernel's own test decoder.

usage: python3 tests/decoder-guest.py HANDSET [scenario ...]

HANDSET is the finished output of scripts/handset-kernel.py. The kernel, /init,
the V4L2 client and the reader on the computer are the ones for the phone. vicodec stands in for
Venus. It is a stateful decoder too, but software, and its format is FWHT. The
disk has the phone's partition map and a made-up venus.mbn.

Not shown here: Venus, its firmware, TrustZone, the IOMMU and USB.
"""
import argparse
import os
from pathlib import Path
import re
import runpy
import select
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts')]
import slot_store as sim

IMAGE = runpy.run_path(str(ROOT / 'scripts/decoder-image.py'))
PC = runpy.run_path(str(ROOT / 'scripts/decoder-ram.py'))
run = IMAGE['run']
# vicodec starts at 640x360.
CLIPS = {
    '240p': [(640, 360, 60)], '240p-long': [(640, 360, 60)], '360p': [(648, 360, 30)], '720p': [(1280, 720, 10)],
    'change': [(640, 360, 20), (800, 480, 20), (640, 360, 20)],
}


def check(ok, message):
    if not ok:
        raise AssertionError(message)


def encoder(linux, folder):
    """The kernel's codec as an ordinary program."""
    codec = linux / 'drivers/media/test-drivers/vicodec'
    stubs = {
        'linux/kernel.h': '#pragma once\n#include <linux/types.h>\n#define min(a, b) ((a) < (b) ? (a) : (b))\n'
                          '#define max(a, b) ((a) > (b) ? (a) : (b))\n#define ARRAY_SIZE(a) (sizeof(a) / sizeof(*(a)))\n'
                          '#define abs(a) ((a) < 0 ? -(a) : (a))\n#define noinline_for_stack __attribute__((noinline))\n'
                          '#define EINVAL 22\n#define round_up(a, b) ((((a) - 1) | ((b) - 1)) + 1)\n#define pr_err(...)\n',
        'linux/types.h': '#pragma once\n#include <stdint.h>\n#include <stdbool.h>\n#include <stddef.h>\n'
                         '#include <asm/types.h>\ntypedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32;\n'
                         'typedef uint64_t u64; typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;\n'
                         'typedef uint16_t __be16, __le16; typedef uint32_t __be32, __le32, __wsum; typedef uint64_t __be64, __le64;\n',
        'linux/bitops.h': '#pragma once\n#define BIT(n) (1U << (n))\n'
                          '#define GENMASK(h, l) (((~0U) << (l)) & (~0U >> (31 - (h))))\n',
        'linux/string.h': '#pragma once\n#include <string.h>\n#include <linux/kernel.h>\n',
        'asm/byteorder.h': '#pragma once\n#include <arpa/inet.h>\n',
    }
    for name, text in stubs.items():
        path = folder / 'stubs' / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
    run('gcc', '-O2', '-w', '-D_GNU_SOURCE', '-I', folder / 'stubs', '-I', codec, ROOT / 'tests/fwht-encode.c',
        codec / 'codec-fwht.c', codec / 'codec-v4l2-fwht.c', '-o', folder / 'encode')
    return folder / 'encode'


def make_clip(program, parts):
    units, pictures = [], []
    for width, height, count in parts:
        raw = run('ffmpeg', '-nostdin', '-v', 'error', '-f', 'lavfi', '-i', f'testsrc2=size={width}x{height}:rate=30',
                  '-vf', 'format=yuv420p,pad=ceil(iw/16)*16:ceil(ih/16)*16', '-frames:v', count, '-pix_fmt', 'nv12', '-f', 'rawvideo', '-', capture_output=True).stdout
        coded = run(program, width, height, input=raw, capture_output=True).stdout
        size, at = width * height * 3 // 2, 0
        while at < len(coded):
            length, = struct.unpack_from('<I', coded, at)
            units.append(coded[at + 4:at + 4 + length])
            pictures.append((width, height, coded[at + 4 + length:at + 4 + length + size]))
            at += 4 + length + size
    return IMAGE['pack']('FWHT', units, pictures)


class Build:
    def __init__(self, handset, folder):
        self.handset, self.dir = handset, folder
        linux = handset / 'linux'
        self.files = IMAGE['compile_programs'](folder)
        (folder / 'vicodec').mkdir()
        codec = linux / 'drivers/media/test-drivers/vicodec'
        modules = folder / 'build'
        modules.mkdir()
        for path in (ROOT / 'native/probe/node-on.c', linux / 'drivers/video/fbdev/vfb.c',
                     linux / 'drivers/media/common/videobuf2/videobuf2-vmalloc.c', *codec.glob('*.[ch]')):
            shutil.copy(path, modules)
        (modules / 'Kbuild').write_text('obj-m += node-on.o vfb.o videobuf2-vmalloc.o vicodec.o\n'
                                        'vicodec-objs := vicodec-core.o codec-fwht.o codec-v4l2-fwht.o\n')
        run('make', '-s', '-C', linux, f'O={handset}/kernel', 'ARCH=arm', 'CROSS_COMPILE=arm-linux-gnueabihf-',
            f'M={modules}', 'modules', stdout=subprocess.DEVNULL)
        made = {name.replace('-', '_'): (modules / f'{name}.ko').read_bytes()
                for name in ('node-on', 'vfb', 'videobuf2-vmalloc', 'vicodec')}
        self.files['modules/node_on.ko'] = made.pop('node_on')
        # The phone's own modules load here too. They only find no Venus.
        found = IMAGE['kernel_modules'](handset, IMAGE['MODULES']) | made
        self.files |= IMAGE['module_files'](found, {'vfb': 'vfb_enable=1 mode_option=240x320M-16@60',
                                                    'vicodec': 'multiplanar=1'})
        program = encoder(linux, folder)
        self.clips = {name: make_clip(program, parts) for name, parts in CLIPS.items()}
        self.clips['vp8'] = b'OFV1VP80' + bytes(16)    # not offered by vicodec
        self.machine = ['qemu-system-arm', '-M', 'virt', '-cpu', 'cortex-a7', '-smp', '2', '-m', '384', '-nographic', '-net', 'none']
        dump = folder / 'virt.dtb'
        run(*self.machine[:2], f'virt,dumpdtb={dump}', *self.machine[3:], stderr=subprocess.DEVNULL)
        for node in ('openflip-first', 'openflip-second'):
            run('fdtput', '-c', dump, f'/{node}')
            # The test waits for a driver of the first one, so that has to be something the kernel knows.
            run('fdtput', '-t', 's', dump, f'/{node}', 'compatible',
                'regulator-fixed' if node == 'openflip-first' else f'openflip,{node}')
            run('fdtput', '-t', 's', dump, f'/{node}', 'regulator-name', node)
            run('fdtput', '-t', 's', dump, f'/{node}', 'status', 'disabled')
        self.dtb = dump

    def disk(self, name, firmware):
        """A sparse disk with the phone's map and KaiOS' system file system."""
        disk = self.dir / f'{name}.disk'
        first, last = sim.synthetic_gpt()
        start, size = sim.PARTITIONS['system']
        with disk.open('wb') as f:
            f.write(first)
            f.truncate(sim.DISK_BYTES)
            f.seek(sim.DISK_BYTES - len(last))
            f.write(last)
        tree = self.dir / f'{name}-system'
        (tree / 'etc/firmware').mkdir(parents=True)
        if firmware:
            (tree / 'etc/firmware/venus.mbn').write_bytes(firmware)
        run('mke2fs', '-q', '-F', '-t', 'ext4', '-b', '4096', '-d', tree, '-E', f'offset={start}', disk,
            size // 4096, stderr=subprocess.DEVNULL)
        return disk

    def start(self, name, firmware=b'\x7fELF' + bytes(658092), clips=None, files=None):
        disk = self.disk(name, firmware)
        before = disk_bytes(disk)
        everything = self.files | (files or {})
        everything |= {f'clips/{key}': data for key, data in (self.clips | (clips or {})).items()}
        ramdisk = self.dir / f'{name}.gz'
        ramdisk.write_bytes(IMAGE['archive'](everything))
        phone = Phone([
            *self.machine, '-dtb', self.dtb, '-kernel', self.handset / 'zImage', '-initrd', ramdisk,
            '-append', 'rdinit=/init ro loglevel=3 panic=-1 console=ttyAMA0', '-no-reboot',
            '-drive', f'file={disk},if=none,format=raw,id=d', '-device', 'virtio-blk-device,drive=d'])
        shown, complete = PC['follow'](phone, lambda text: None)
        phone.close()
        (self.dir / f'{name}.log').write_bytes(phone.all)
        check(complete, f'No end, see {self.dir}/{name}.log')
        check(disk_bytes(disk) == before, 'The test wrote to the disk')
        lines = [line.split(' ', 1)[1] for line in re.findall(r'OPENFLIP_DECODER (\d+ .*?)\r*\n', phone.all.decode(errors='replace'))]
        # The reader has to see all that the phone said.
        check({line.split(' ', 1)[1] for line in shown} == set(lines), 'The reader missed something')
        while lines[1].startswith('hello'):    # until the reader answered
            del lines[0]
        half = lines.index('end') + 1
        check(lines[:half] == lines[half:2 * half], 'The second copy of the log differs')
        return [line for line in lines[:half] if not line.startswith('kernel ')]


class Phone:
    """The guest's console in place of the serial port."""

    def __init__(self, command):
        self.vm = subprocess.Popen([str(word) for word in command], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                   stderr=subprocess.DEVNULL)
        self.all = b''

    def read(self, size):
        if not select.select([self.vm.stdout], [], [], 0.1)[0]:
            return b''
        data = os.read(self.vm.stdout.fileno(), size)
        if not data:
            raise OSError('QEMU ended')
        self.all += data
        return data

    def write(self, data):
        self.vm.stdin.write(data)
        self.vm.stdin.flush()

    def close(self):
        try:
            self.vm.wait(10)
        finally:
            self.vm.kill()


def disk_bytes(disk):
    start, size = sim.PARTITIONS['system']
    with disk.open('rb') as f:
        f.seek(start)
        return f.read(64 << 20)    # everything that mke2fs and the files use is at its start


def scenario_pass(build):
    lines = build.start('pass')
    check(lines[-2] == 'pass', lines[-2:])
    good = [line for line in lines if line.startswith('ok ') and 'pictures=' in line]
    check(len(good) == 16 and all('wrong=0' in line and 'other_size=0' in line for line in good), good)
    check(any(line.startswith('ok change') and 'pictures=60/60' in line and 'changes=2' in line for line in good), good)
    check(any(line.startswith('ok 240p jump ') and 'pictures=80/60' in line for line in good), good)
    # 20 + 19 + ... + 9 pictures before the jumps, and the whole film after the last
    check(any(line.startswith('ok 240p jumps') and 'pictures=234/60' in line for line in good), good)
    check(sum(line.split()[2] == 'files' and 'twice=0' in line for line in good) == 4 and any('jumps=12' in line for line in good), good)
    check('skip vp8 check: not among its codecs' in lines, lines)
    check(any(re.match(r'scale us=[1-9]', line) for line in lines), lines)
    shown = next(line for line in lines if line.startswith('screen '))
    check(int(re.search(r'shown=(\d+)', shown)[1]) > 0, shown)
    check('ok file 658096 bytes' in lines, lines)
    check('ok iommu openflip-first' in lines, lines)
    return lines


def scenario_wrong(build):
    """One bit in one checksum has to fail the test."""
    clip = bytearray(build.clips['240p'])
    clip[24 + 12 * 33 + 4] ^= 1
    lines = build.start('wrong', clips={'240p': bytes(clip)})
    check('fail 240p the first clip is wrong' in lines, lines)
    check(any(line.startswith('bad 240p check') and 'wrong=1 first=33' in line for line in lines), lines)
    return lines


def scenario_file(build):
    for firmware, word in ((None, 'fail file no venus.mbn'), (b'x' * 5000, 'fail file not a firmware')):
        lines = build.start(f'file{len(firmware or b"")}', firmware=firmware)
        check(word in lines and not any(line.startswith('step') for line in lines), lines)
    return lines


def scenario_iommu(build):
    """The first device gets no driver."""
    good = build.dtb
    build.dtb = build.dir / 'no-driver.dtb'
    shutil.copy(good, build.dtb)
    run('fdtput', '-t', 's', build.dtb, '/openflip-first', 'compatible', 'openflip,nobody')
    lines = build.start('iommu')
    build.dtb = good
    check(lines[-2] == 'fail iommu its driver gave up', lines)
    return lines


def scenario_driver(build):
    """No decoder appears, as when Venus doesn't start."""
    order = build.files['modules/order'].replace(b'vicodec multiplanar=1\n', b'')
    lines = build.start('driver', files={'modules/order': order})
    check(lines[-2] == 'fail decoder its driver gave up', lines)
    return lines


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('handset', type=Path)
    parser.add_argument('scenario', nargs='*')
    parser.add_argument('--keep', type=Path, help='folder for the logs')
    args = parser.parse_args()
    known = {name[9:]: value for name, value in globals().items() if name.startswith('scenario_')}
    with tempfile.TemporaryDirectory() as folder:
        folder = args.keep.resolve() if args.keep else Path(folder)
        folder.mkdir(exist_ok=True, parents=True)
        build = Build(args.handset.resolve(), folder)
        for name in args.scenario or known:
            lines = known[name](build)
            print(f'ok {name}', *(f'\n   {line}' for line in lines if args.keep), sep='', flush=True)
    print('OPENFLIP_DECODER_GUEST_OK')


if __name__ == '__main__':
    main()
