"""First install of a signed OpenFlip release on the TA-1168, over USB.

usage: install-phone.py prepare BUNDLE LOADER OUT --keyring CERT --backup FOLDER
                                                              in Linux or WSL
       install-phone.py check OUT                             offline
       install-phone.py write OUT --erase-kaios               from Windows
       install-phone.py write OUT --keep-data                 from Windows
       install-phone.py loader OUT                            from Windows

prepare checks the signature and unpacks the release. LOADER is the
OpenFlip-lk2nd-normal.img that came with it. FOLDER is the phone's own backup
from scripts/copy-firmware.py, and prepare checks all of it: OpenFlip runs the
modem, which writes to its own calibration, and only a backup brings that back.
The video decoder's firmware is copied from there as well, because write
overwrites the only one on the phone. So OUT is private: it must not be given to
anybody. With --no-backup there is no way back for the calibration, and the
processor has to decode all video. write fills the system and cache
partitions, then starts OpenFlip with the new boot loader in RAM. The installed
loader stays, so a failed first start changes nothing that the phone needs to
start again. --erase-kaios also starts an empty userdata, so everything that was
on the phone is gone. --keep-data installs again on a phone that already runs
OpenFlip. loader makes the boot loader permanent. It comes last, after the phone
has started, and only it writes to boot.
Nothing here touches the modem, calibration, recovery or the partition table.
See docs/releases.md.
"""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import runpy
import struct
import subprocess
import sys
import tempfile
import time

import ram_fastboot as fb
from ram_fastboot import require
import slot_store as slots

ROOT = Path(__file__).resolve().parents[1]
LOADER = 'OpenFlip-lk2nd-normal.img'
BLOCK, MIB = 4096, 1 << 20
PIECE = 16 * MIB
FILES = ('root.img', 'boot.img', 'data.img')
VENUS = '/etc/firmware/venus.mbn', '/lib/openflip/firmware/venus.mbn'    # in KaiOS' system, and in our /var


def sparse(offset, data):
    """One raw chunk at offset, in Android's sparse format. lk2nd skips the rest."""
    require(not offset % BLOCK and not len(data) % BLOCK and data, 'Unaligned write')
    skip, count = offset // BLOCK, len(data) // BLOCK
    chunks = [struct.pack('<2H2I', 0xcac3, 0, skip, 12)] if skip else []
    chunks += [struct.pack('<2H2I', 0xcac1, 0, count, 12 + len(data)), data]
    return struct.pack('<I4H4I', 0xed26ff3a, 1, 0, 28, 12, BLOCK, skip + count, 1 + bool(skip), 0) + b''.join(chunks)


def empty_data(path):
    """A small ext4 for userdata. OpenFlip grows it at the first start and never
    formats by itself. The group layout and the journal keep their size then."""
    subprocess.run(['mkfs.ext4', '-q', '-F', '-b', '4096', '-I', '256', '-i', '8192', '-m', '1', '-J', 'size=16',
                    '-L', 'openflip-data', '-E', 'lazy_itable_init=0,lazy_journal_init=0', path, '64M'],
                   check=True, stdout=subprocess.DEVNULL)


def read_file(image, name):
    """One file of an ext4 image, or nothing. debugfs reports no errors by its exit code."""
    return subprocess.run(['debugfs', '-R', f'cat {name}', image], capture_output=True).stdout


def check_backup(folder, parts=None):
    """Every partition of the backup, with its size and checksum."""
    copier = runpy.run_path(str(ROOT / 'scripts/copy-firmware.py'))
    found = copier['verify'](folder, parts or copier['plan']())
    print(f'The backup is complete: {", ".join(found)}')


def video_firmware(backup, data):
    """Put the phone's own firmware for the video decoder into the new /var."""
    system = backup / 'system.bin'
    found = read_file(system, VENUS[0])
    require(found.startswith(b'\x7fELF') and BLOCK < len(found) < 4 * MIB, f'No {VENUS[0]} in {system}')
    with tempfile.TemporaryDirectory() as scratch:
        (Path(scratch) / 'firmware').write_bytes(found)
        folders = [str(path) for path in reversed(Path(VENUS[1]).parents)][1:]
        commands = [*(f'mkdir {name}' for name in folders), f'write firmware {VENUS[1]}', f'sif {VENUS[1]} mode 0100600',
                    *(f'sif {name} {field} 0' for name in (*folders, VENUS[1]) for field in ('uid', 'gid'))]
        subprocess.run(['debugfs', '-w', '-f', '-', data.resolve()], input='\n'.join(commands).encode(), cwd=scratch,
                       check=True, capture_output=True)
    subprocess.run(['e2fsck', '-fn', data], check=True, capture_output=True)
    require(read_file(data, VENUS[1]) == found, "The video decoder's firmware could not be copied")
    print(f"The video decoder's firmware comes along, {len(found):,} bytes")


def plan(root, boot, data, release):
    """Every write in order, as (partition, offset, bytes). The records come last."""
    def place(kind, slot, blob):
        name = 'system' if kind == 'root' else 'cache'
        yield from pieces(name, slots.address(kind, slot, 0, len(blob)) - slots.PARTITIONS[name][0], blob)

    def pieces(name, at, blob):
        for start in range(0, len(blob), PIECE):
            piece = blob[start:start+PIECE]
            yield name, at + start, piece + bytes(-len(piece) % BLOCK)

    entry = release, len(boot), len(root), sha256(boot).digest(), sha256(root).digest()
    record = slots.State(1, release, 0, slots.ABSENT, 0, (entry, None)).encode()
    records = [('cache', slots.REGIONS['state', copy][0] - slots.PARTITIONS['cache'][0]) for copy in (0, 1)]
    # Without a record the loader waits in Fastboot, whatever else is half written.
    yield from ((name, at, bytes(BLOCK)) for name, at in records)
    yield from pieces('userdata', 0, data)
    yield from place('root', 0, root)
    yield from place('boot', 0, boot)
    yield from ((name, at, record.ljust(BLOCK, b'\0')) for name, at in records)


def check_loader(data):
    """Only the reviewed build may reach the boot partition."""
    checker = runpy.run_path(str(ROOT / 'scripts/check-normal-loader.py'))
    checker['check_image'](data)
    require(sha256(data).hexdigest() == checker['DIGEST'], 'Unreviewed boot loader')
    return data


def prepare(bundle, loader, out, keyring, backup):
    image = check_loader(loader.read_bytes())
    if backup:
        check_backup(backup)
    release = runpy.run_path(str(ROOT / 'scripts/release-bundle.py'))
    found = release['verify'](bundle, keyring)
    release['rauc'](keyring, 'extract', bundle, out)
    for path in out.iterdir():
        if path.name not in FILES:
            path.unlink()
    (out / LOADER).write_bytes(image)
    empty_data(out / 'data.img')
    if backup:
        video_firmware(backup, out / 'data.img')
    (out / 'release.json').write_text(json.dumps({
        'version': found['version'], 'release': release['release_number'](found['version']),
        'build': found['build'], **{name: sha256((out / name).read_bytes()).hexdigest() for name in FILES}},
        indent=1) + '\n')


def load(directory):
    about = json.loads((directory / 'release.json').read_text())
    root, boot, data = ((directory / name).read_bytes() for name in FILES)
    for name, found in zip(FILES, (root, boot, data)):
        require(sha256(found).hexdigest() == about[name], f'{name} changed since prepare')
    require(boot.startswith(b'ANDROID!') and root.startswith(b'hsqs'), 'Unexpected release files')
    print(f'OpenFlip {about["version"]}, root {len(root):,} bytes, boot {len(boot):,} bytes')
    return root, boot, data, about['release']


def normal_loader(directory):
    return check_loader((directory / LOADER).read_bytes())


def flash(usb, name, data):
    usb.download(data)
    usb.send(f'flash:{name}'.encode())
    usb.response(timeout=60000)


def open_writer(usb):
    """Only the diagnostic loader accepts writes."""
    loader = fb.Loader(*usb)
    loader.identify((fb.INSTALLED, fb.BRANDED), check_split=True)
    for name in ('system', 'cache', 'userdata'):
        require(int(loader.getvar('partition-size:' + name), 0) == slots.PARTITIONS[name][1],
                f'Unexpected {name} partition')
    return loader


def write(directory, keep_data):
    image = normal_loader(directory)
    root, boot, data, release = load(directory)
    writes = list(plan(root, boot, b'' if keep_data else data, release))
    with fb.connection() as usb:
        loader = open_writer(usb)
        total = sum(len(data) for _, _, data in writes)
        done = 0
        for name, offset, data in writes:
            flash(loader, name, sparse(offset, data))
            done += len(data)
            print(f'\r{done * 100 // total}% written', end='', flush=True)
        print()
        loader.boot(image)
    print('OpenFlip is starting from storage with the new boot loader in RAM.\n'
          'Try calls, the camera and the web. A damaged part only shows when it is used. If all is\n'
          'well, switch the phone off, start the installed loader again and run: install-phone.py loader')


def write_loader(directory):
    image = normal_loader(directory)
    load(directory)
    with fb.connection() as usb:
        flash(open_writer(usb), 'lk2nd', image)
    print('The boot loader is installed. Hold Volume Down at power on for Fastboot.')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
                                     allow_abbrev=False)
    parser.add_argument('command', choices=('prepare', 'check', 'write', 'loader'))
    parser.add_argument('paths', nargs='+', type=Path)
    parser.add_argument('--keyring', type=Path)
    source = parser.add_mutually_exclusive_group()
    source.add_argument('--backup', type=Path, help="this phone's folder from scripts/copy-firmware.py")
    source.add_argument('--no-backup', action='store_true', help='go without the video decoder, and without a way back for the calibration')
    consent = parser.add_mutually_exclusive_group()
    consent.add_argument('--erase-kaios', action='store_true', help='erase everything on the phone, also its userdata')
    consent.add_argument('--keep-data', action='store_true', help='the phone already runs OpenFlip')
    args = parser.parse_args(argv)
    if len(args.paths) != (3 if args.command == 'prepare' else 1):
        parser.error('wrong number of paths')
    if args.command == 'prepare':
        if not args.keyring:
            parser.error('prepare needs --keyring')
        if not args.backup and not args.no_backup:
            parser.error("the installation overwrites the phone's only copy of its video decoder's firmware, and OpenFlip's "
                         'modem writes to the calibration. Give the backup of this phone with --backup, or go without '
                         'the decoder and a way back with --no-backup')
        prepare(*args.paths, args.keyring, args.backup)
    elif args.command == 'check':
        normal_loader(*args.paths)
        load(*args.paths)
    elif args.command == 'write':
        if not args.erase_kaios and not args.keep_data:
            parser.error('write erases the whole phone with --erase-kaios. Use --keep-data to install OpenFlip again')
        write(*args.paths, args.keep_data)
    else:
        write_loader(*args.paths)


if __name__ == '__main__':
    main()
