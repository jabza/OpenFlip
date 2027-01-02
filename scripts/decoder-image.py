#!/usr/bin/env python3
"""Build the RAM image that tries the hardware video decoder once.

usage: python3 scripts/decoder-image.py [--work DIR] [--trace] [--on] --out DIR

With --trace the decoder's driver says what each of its first steps answered,
and what it and the firmware say to each other when a film changes its size.
With --on the decoder is on from the start, as in the phone's system.

Needs the finished build of scripts/handset-kernel.py in WORK/handset, the
panel files of scripts/phone-sources.py in WORK/phone, and ffmpeg with libx264
and libvpx. The clips are test patterns made here. Their checksums come from
ffmpeg's own decoder. Nothing from a phone is used. See docs/video-decoder.md.
No USB or phone access.
"""
import argparse
from hashlib import sha256
import lzma
import os
from pathlib import Path
import re
import runpy
import shutil
import struct
import subprocess
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[1]
INITRAMFS = runpy.run_path(str(ROOT / 'scripts/handset-initramfs.py'))
IMAGE = 'OpenFlip-nokia-beatles-decoder.img'
CMDLINE = 'quiet splash rdinit=/init ro loglevel=3 vt.global_cursor_default=0 panic=10'
PROGRAM = ('native/probe/decoder.c', 'native/probe/v4l2-decode.c', 'native/web/film-scale.c', 'native/boot/slot-root.c', 'native/power.c')
MODULES = ('venus_core', 'venus_dec')
PANELS = ('nokia,beatles-gc9305-panel.bin', 'nokia,beatles-gc9305-ext-panel.bin')
AUD = b'\0\0\0\1\x09'
# name: codec and [(width, height, seconds, kbit/s, H.264 profile)]
CLIPS = {
    '240p': ('H264', [(426, 240, 2, 300, 'main')]),
    '240p-long': ('H264', [(426, 240, 6, 250, 'main')]),
    '360p': ('H264', [(640, 360, 2, 600, 'high')]),
    '720p': ('H264', [(1280, 720, 1, 1500, 'high')]),
    'vp8': ('VP80', [(426, 240, 2, 300, None)]),
    'change': ('H264', [(256, 144, 1, 150, 'main'), (426, 240, 1, 300, 'main'), (256, 144, 1, 150, 'main')]),
}
FPS = 30


def run(*args, **options):
    return subprocess.run([str(arg) for arg in args], check=True, **options)


def pack(codec, units, pictures):
    """units: coded pictures. pictures: (width, height, NV12 bytes) in the order they are shown."""
    if len(units) != len(pictures):
        raise SystemExit(f'{len(units)} coded and {len(pictures)} shown pictures')
    width, height, _ = pictures[0]
    head = struct.pack('<4s4s4I', b'OFV1', codec.encode(), width, height, len(units), FPS)
    table = b''.join(struct.pack('<IIHH', len(unit), zlib.crc32(data), w, h)
                     for unit, (w, h, data) in zip(units, pictures))
    return head + table + b''.join(units)


def coded_pictures(codec, data):
    if codec == 'H264':
        if not data.startswith(AUD):
            raise SystemExit('No access unit delimiters')
        return [AUD + part for part in data.split(AUD)[1:]]
    at, units = struct.unpack_from('<H', data, 6)[0], []    # IVF
    while at < len(data):
        size, = struct.unpack_from('<I', data, at)
        units.append(data[at + 12:at + 12 + size])
        at += 12 + size
    return units


def raw_pictures(command, width, height):
    data = run(*command, '-pix_fmt', 'nv12', '-f', 'rawvideo', '-', capture_output=True).stdout
    size = width * height * 3 // 2
    return [(width, height, data[at:at + size]) for at in range(0, len(data), size)]


def make_clip(codec, parts, scratch):
    units, pictures = [], []
    for width, height, seconds, rate, profile in parts:
        source = f'testsrc2=size={width}x{height}:rate={FPS}:duration={seconds},format=yuv420p'
        command = ['ffmpeg', '-nostdin', '-v', 'error', '-y', '-f', 'lavfi', '-i', source, '-threads', '1',
                   '-b:v', f'{rate}k', '-g', '60']
        if codec == 'H264':
            path = scratch / 'part.h264'
            command += ['-c:v', 'libx264', '-profile:v', profile, '-bf', '2', '-preset', 'medium',
                        '-x264-params', 'aud=1:scenecut=0', '-f', 'h264', path]
        else:
            path = scratch / 'part.ivf'
            # No hidden pictures, so that every coded one is shown.
            command += ['-c:v', 'libvpx', '-auto-alt-ref', '0', '-lag-in-frames', '0', '-deadline', 'realtime', path]
        run(*command)
        units += coded_pictures(codec, path.read_bytes())
        pictures += raw_pictures(['ffmpeg', '-nostdin', '-v', 'error', '-i', path, '-fps_mode', 'passthrough'],
                                 width, height)
    return pack(codec, units, pictures)


def build_modules(handset, folder, sources):
    """sources: module source files. Built against the finished kernel."""
    folder.mkdir()
    for source in sources:
        shutil.copy(source, folder)
    names = [Path(source).stem for source in sources if Path(source).suffix == '.c']
    (folder / 'Kbuild').write_text(f'obj-m += {" ".join(name + ".o" for name in names)}\n')
    run('make', '-s', '-C', handset / 'linux', f'O={handset}/kernel', 'ARCH=arm',
        f'CROSS_COMPILE={os.environ.get("CROSS_COMPILE", "arm-linux-gnueabihf-")}', f'M={folder}', 'modules',
        stdout=subprocess.DEVNULL)
    return {name.replace('-', '_'): (folder / f'{name}.ko').read_bytes() for name in names}


def traced(handset, folder):
    """The decoder's driver with native/probe/venus-trace.patch, for the kernel that's there."""
    shutil.copytree(handset / 'linux/drivers/media/platform/qcom/venus', folder)
    run('patch', '-s', '-p0', '-d', folder, '-i', ROOT / 'native/probe/venus-trace.patch')
    run('make', '-s', '-C', handset / 'linux', f'O={handset}/kernel', 'ARCH=arm',
        f'CROSS_COMPILE={os.environ.get("CROSS_COMPILE", "arm-linux-gnueabihf-")}', f'M={folder}', 'modules',
        stdout=subprocess.DEVNULL)
    return {name.replace('-', '_'): (folder / f'{name}.ko').read_bytes() for name in ('venus-core', 'venus-dec')}


def needs(data):
    """Modules that have to be loaded before this one."""
    words, = re.findall(rb'\0depends=([^\0]*)\0', b'\0' + data)
    return [word.replace('-', '_') for word in words.decode().split(',') if word]


def kernel_modules(handset, names):
    """These modules of the kernel build and everything they need, in the order to load them."""
    found = {path.name[:-len('.ko.xz')].replace('-', '_'): path for path in (handset / 'modules').rglob('*.ko.xz')}
    modules = {}

    def add(name):
        if name in modules:
            return
        if name not in found:
            raise SystemExit(f'The kernel build has no {name}')
        data = lzma.decompress(found[name].read_bytes())
        for other in needs(data):
            add(other)
        modules[name] = data

    for name in names:
        add(name)
    return modules


def module_files(modules, options={}):
    """Files for /modules. order has a name and its options on each line."""
    loaded = set()
    for name, data in modules.items():
        if set(needs(data)) - loaded:
            raise SystemExit(f'{name} needs {set(needs(data)) - loaded} first')
        loaded.add(name)
    order = ''.join(f'{name} {options.get(name, "")}'.strip() + '\n' for name in modules)
    return {**{f'modules/{name}.ko': data for name, data in modules.items()}, 'modules/order': order.encode()}


def compile_programs(folder):
    compiler = os.environ.get('CROSS_COMPILE', 'arm-linux-gnueabihf-') + 'gcc'
    run(compiler, *INITRAMFS['FLAGS'], *(ROOT / name for name in PROGRAM), '-o', folder / 'init', '-lm')
    run(compiler, *INITRAMFS['FLAGS'], ROOT / 'native/probe/serial.c', '-o', folder / 'serial')
    return {'init': (folder / 'init').read_bytes(), 'bin/openflip-serial': (folder / 'serial').read_bytes()}


def archive(files):
    folders = {str(parent) for name in files for parent in Path(name).parents} - {'.'}
    return INITRAMFS['gzip'].compress(INITRAMFS['cpio']([
        *((name, 0o40755, (0, 0), b'') for name in sorted(folders | {'dev', 'proc', 'sys'})),
        ('dev/console', 0o20600, (5, 1), b''),
        *((name, 0o100755 if name.startswith(('init', 'bin/')) else 0o100644, (0, 0), data)
          for name, data in files.items())]), 9, mtime=0)


def board(source, output, on):
    """Only the decoder's memory is on from the start. The test switches on the
    IOMMU and then the decoder, once its log reaches the computer. Or all of it
    is on, as it will be in the phone's system."""
    shutil.copy(source, output)
    run('fdtput', '-t', 's', output, '/reserved-memory/venus', 'status', 'okay')
    for node in ('/soc@0/iommu@1e20000', '/soc@0/video-codec@1d00000'):
        state = run('fdtget', '-t', 's', output, node, 'status', capture_output=True, text=True).stdout.strip()
        if state != 'disabled':
            raise SystemExit(f'{node} is {state}')
        if on:
            run('fdtput', '-t', 's', output, node, 'status', 'okay')
    name = run('fdtget', '-t', 's', output, '/soc@0/video-codec@1d00000', 'firmware-name', capture_output=True,
               text=True).stdout.strip()
    if name != 'venus.mbn':
        raise SystemExit(f'The decoder asks for {name}')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--work', type=Path, default=Path(os.environ.get('WORK', Path.home() / '.cache/openflip')))
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--trace', action='store_true')
    parser.add_argument('--on', action='store_true', help='the decoder is on from the start, as in the phone\'s system')
    args = parser.parse_args()
    handset = args.work.resolve() / 'handset'
    with tempfile.TemporaryDirectory() as scratch:
        scratch = Path(scratch)
        files = compile_programs(scratch)
        helper = build_modules(handset, scratch / 'modules', [ROOT / 'native/probe/node-on.c'])
        modules = kernel_modules(handset, MODULES)
        if args.trace:
            modules |= traced(handset, scratch / 'traced')
        files |= {'modules/node_on.ko': helper['node_on'], **module_files(modules)}
        files |= {f'clips/{name}': make_clip(codec, parts, scratch) for name, (codec, parts) in CLIPS.items()}
        files |= {f'lib/firmware/{name}': (args.work / 'phone' / name).read_bytes() for name in PANELS}
        source = scratch / 'image'
        source.mkdir()
        (source / 'initramfs.gz').write_bytes(archive(files))
        shutil.copy(handset / 'zImage', source)
        shutil.copy(handset / 'kernel/System.map', source)
        board(handset / 'openflip-beatles.dtb', source / 'board.dtb', args.on)
        image = runpy.run_path(str(ROOT / 'scripts/release-bundle.py'))['boot_image'](source, CMDLINE)
    args.out.mkdir(parents=True, exist_ok=True)
    (args.out / IMAGE).write_bytes(image)
    (args.out / 'SHA256SUMS').write_text(f'{sha256(image).hexdigest()}  {IMAGE}\n')
    print(f'OPENFLIP_DECODER_IMAGE_OK {len(image)} bytes, SHA256 {sha256(image).hexdigest()}')


if __name__ == '__main__':
    main()
