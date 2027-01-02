"""Start the real kernel and the real early start in QEMU, on a made-up disk.

usage: python3 tests/early-init.py KERNEL_OUT TOOLS [--updates DIR] [scenario ...]

KERNEL_OUT is what scripts/handset-kernel.py made, with linux, kernel and
zImage. TOOLS is an ARM root with e2fsck and mke2fs, such as the Buildroot
target. The disk has the phone's partition map. What stands in for systemd
(tests/early-guest.c) reports the mounts and switches off. USB is the real
gadget driver on Linux's own dummy controller, and scripts/send-root.py sends.

Not shown here: the phone's eMMC, its USB controller, its loader and watchdog.
A cut stops QEMU but keeps every write that the kernel has sent.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
import os
from pathlib import Path
import re
import runpy
import select
import shutil
import socket
import subprocess
import tempfile
import threading
import time
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts')]
import slot_store as sim

INITRAMFS = runpy.run_path(str(ROOT / 'scripts/handset-initramfs.py'))
SENDER = runpy.run_path(str(ROOT / 'scripts/send-root.py'))
BASE, SIZE = sim.PARTITIONS['userdata']
NUMBER = list(sim.PARTITIONS).index('userdata') + 1
BLOCKS = SIZE // 4096
BUILD_TIME = 1_900_000_000    # later than QEMU's clock
MARK = b'OPENFLIP_FACTORY_RESET 1\n'
RESULTS = {}


def run(*args, **options):
    return subprocess.run([str(arg) for arg in args], check=True, **options)


def check(ok, message):
    if not ok:
        raise AssertionError(message)


def copy_program(tools, tree, names):
    """The programs with the libraries they name, and no more."""
    folders = [tools / name for name in ('usr/sbin', 'sbin', 'usr/lib', 'lib', 'usr/lib/arm-linux-gnueabihf')]
    todo, done = list(names), set()
    while todo:
        name = todo.pop()
        if name in done:
            continue
        done.add(name)
        source = next((folder / name for folder in folders if (folder / name).exists()), None)
        check(source, f'{name} is not in {tools}')
        shutil.copy(source.resolve(), tree / ('usr/sbin' if name in names else 'usr/lib') / name)
        dynamic = run('arm-linux-gnueabihf-readelf', '-d', '-l', source, capture_output=True, text=True).stdout
        todo += re.findall(r'NEEDED.*\[(.+)\]', dynamic)
        todo += [Path(path).name for path in re.findall(r'interpreter: (\S+)\]', dynamic)]


class Build:
    def __init__(self, kernel, tools, updates, directory):
        self.dir, self.kernel = directory, kernel
        flags = [*INITRAMFS['FLAGS'], '-I', ROOT / 'native/boot', f'-DTEST_DATA="vda{NUMBER}"', ROOT / 'tests/early-guest.c']
        run('arm-linux-gnueabihf-gcc', *flags, '-o', directory / 'systemd')
        run('arm-linux-gnueabihf-gcc', *flags, '-DUSB', '-o', directory / 'usb')
        tree = directory / 'root'
        for name in ('dev', 'proc', 'sys', 'run', 'var', 'etc', 'usr/sbin', 'usr/lib/systemd'):
            (tree / name).mkdir(parents=True)
        (tree / 'sbin').symlink_to('usr/sbin')
        (tree / 'lib').symlink_to('usr/lib')
        shutil.copy(directory / 'systemd', tree / 'usr/lib/systemd/systemd')
        copy_program(tools, tree, ('e2fsck', 'mke2fs'))
        # Something to send that can not be compressed.
        (tree / 'usr/lib/filler').write_bytes(os.urandom(2 << 20))
        run('mksquashfs', tree, directory / 'root.squashfs', '-noappend', '-no-progress', '-quiet', '-all-root',
            '-comp', 'zstd', stdout=subprocess.DEVNULL)
        self.squashfs = (directory / 'root.squashfs').read_bytes()
        bundle = runpy.run_path(str(updates / 'release-bundle.py' if (updates / 'release-bundle.py').exists()
                                    else ROOT / 'scripts/release-bundle.py'))
        self.image, self.words = bundle['root_image'](self.squashfs)
        INITRAMFS['compile_init'](directory / 'init', BUILD_TIME, updates)
        init = (directory / 'init').read_bytes()
        (directory / 'initramfs').write_bytes(INITRAMFS['archive']({'init': init}))
        modules = directory / 'modules'
        modules.mkdir()
        for name in ('usb/gadget/udc/dummy_hcd.c', 'usb/class/cdc-acm.c', 'usb/class/cdc-acm.h'):
            shutil.copy(kernel / 'linux/drivers' / name, modules)
        (modules / 'Kbuild').write_text('obj-m += dummy_hcd.o cdc-acm.o\n')
        run('make', '-s', '-C', kernel / 'linux', f'O={kernel}/kernel', 'ARCH=arm',
            'CROSS_COMPILE=arm-linux-gnueabihf-', f'M={modules}', 'modules', stdout=subprocess.DEVNULL)
        files = {'init': (directory / 'usb').read_bytes(), 'early': init,
                 **{name: (modules / name).read_bytes() for name in ('dummy_hcd.ko', 'cdc-acm.ko')}}
        (directory / 'initramfs-usb').write_bytes(INITRAMFS['archive'](files))


class Phone:
    devices, more, limit = (), '', 150    # more of QEMU's devices, more words for the kernel, and seconds

    def __init__(self, build, name):
        self.build, self.name = build, name
        self.disk, self.log = build.dir / f'{name}.disk', build.dir / f'{name}.log'
        first, last = sim.synthetic_gpt()
        with self.disk.open('wb') as f:
            f.write(first)
            f.seek(sim.PARTITIONS['system'][0])
            f.write(build.image)
            f.truncate(sim.DISK_BYTES)
            f.seek(sim.DISK_BYTES - len(last))
            f.write(last)
        self.at = f'{self.disk}?offset={BASE}'

    def data(self, label='openflip-data', blocks=BLOCKS):
        """As docs/boot.md says for the installation."""
        run('mke2fs', '-q', '-F', '-t', 'ext4', '-T', 'default', '-b', '4096', '-m', '1', '-J', 'size=16', '-L', label, '-E', f'offset={BASE}', self.disk, blocks,
            stderr=subprocess.DEVNULL)

    def debugfs(self, *commands):
        for command in commands:
            run('debugfs', '-w', '-R', command, self.at, capture_output=True)

    def label(self):
        with self.disk.open('rb') as f:
            f.seek(BASE + 1024 + 0x78)
            return f.read(16).rstrip(b'\0').decode(errors='replace')

    def mark(self):
        with self.disk.open('rb') as f:
            f.seek(BASE + SIZE - 512)
            return f.read(len(MARK)) == MARK

    def digest(self):
        """Every 4 KiB of the disk that isn't zero. Not by what the host has allocated, which changes by itself."""
        found, at = {}, 0
        with self.disk.open('rb') as f:
            while True:
                try:
                    at = os.lseek(f.fileno(), at, os.SEEK_DATA) & -4096
                except OSError:
                    return found
                end = os.lseek(f.fileno(), at, os.SEEK_HOLE)
                f.seek(at)
                for at in range(at, end, 4096):
                    block = f.read(4096)
                    if block.strip(b'\0'):
                        found[at] = sha256(block).digest()
                at += 4096

    def sound(self):
        run('e2fsck', '-fn', self.at, capture_output=True)

    def start(self, words='', *, usb=False, cut=None, peer=None):
        """Returns what the phone reported. cut: (text, seconds), power off so long after that line."""
        slot = '' if 'openflip.ram=' in words or 'noslot' in words else f'openflip.slot=a openflip.release=100000099 {self.build.words} '
        command = ['qemu-system-arm', '-M', 'virt', '-cpu', 'cortex-a7', '-smp', '2', '-m', '512M', '-nographic',
                   '-monitor', 'none', '-no-reboot', '-kernel', self.build.kernel / 'zImage',
                   '-initrd', self.build.dir / ('initramfs-usb' if usb else 'initramfs'),
                   '-append', f'console=ttyAMA0 panic=1 rdinit=/init ro loglevel=6 {slot}{words} {self.more}',
                   '-drive', f'file={self.disk},format=raw,if=none,id=emmc,discard=unmap',
                   '-device', 'virtio-blk-device,drive=emmc',
                   *(('-netdev', 'user,id=net', '-device', 'virtio-net-device,netdev=net') if usb else ('-nic', 'none')), *self.devices]
        qemu = subprocess.Popen([str(part) for part in command], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT)
        clock = threading.Timer(self.limit, qemu.kill)
        clock.start()
        found, text = {}, []
        try:
            for raw in qemu.stdout:
                line = raw.decode(errors='replace').rstrip()
                text.append(line)
                if match := re.search(r'\bTEST (\S+?)=(.*)', line):
                    found[match[1]] = match[2]
                if match := re.search(r'OPENFLIP_BOOT (\d+) (\S+) (\S+)', line):
                    found['ms'], found['slot'], found['state'] = match.groups()
                if match := re.search(r'OPENFLIP_BOOT_FAIL (.*)', line):
                    found['boot_fail'] = match[1]
                if 'reboot: Restarting system' in line:
                    found['restart'] = True
                if 'TEST_DONE' in line:
                    found['done'] = True
                if cut and cut[0] in line:
                    time.sleep(cut[1])
                    qemu.kill()
                    found['cut'] = True
                    break
        finally:
            clock.cancel()
            qemu.kill()
            qemu.wait()
            with self.log.open('a') as log:
                log.write('\n'.join((f'--- {words}', *text, '')))
        found['text'] = '\n'.join(text)
        RESULTS.setdefault(self.name, []).append(f"{found.get('state', found.get('boot_fail', 'cut'))} {found.get('ms', '-')} ms")
        return found


def normal(build):
    """Ordinary starts: mounts, what was written stays, the clock, the panic setting."""
    phone = Phone(build, 'normal')
    phone.data()
    seen = phone.start('test.do=keep')
    check(seen.get('state') == 'ok' and seen['slot'] == 'a' and seen.get('done'), seen['text'])
    check(seen['/'].startswith('squashfs,ro'), seen['/'])
    options = seen['/var'].split(',')
    check(options[0] == 'ext4' and {'rw', 'nosuid', 'nodev', 'noatime', 'commit=30', 'errors=remount-ro'} <= set(options),
          seen['/var'])
    check(seen['/run'].startswith('tmpfs,rw,nosuid,nodev') and 'mode=755' in seen['/run'], seen['/run'])
    check(seen['/dev'].startswith('devtmpfs') and seen['/sys'].startswith('sysfs'), seen['text'])
    check(int(seen['time']) >= BUILD_TIME and seen['panic'] == '5', seen['text'])
    check((seen['keep'], seen['failed'], seen['tmp'], seen['init']) == ('-', '-', '41777', '-1'), seen['text'])
    phone.sound()
    check(phone.start()['keep'] == 'mine', 'the data of the last start are gone')


def grow(build):
    """The small file system of the installer grows to the whole partition, also after a cut."""
    phone = Phone(build, 'grow')
    phone.data(blocks=16384)
    seen = phone.start('test.do=keep')
    check(seen.get('state') == 'grown' and int(seen['size']) > 2_300_000_000, seen['text'])
    phone.sound()
    seen = phone.start()
    check((seen['state'], seen['keep']) == ('ok', 'mine'), seen['text'])
    phone = Phone(build, 'grow-cut')
    phone.data(blocks=16384)
    phone.start(cut=('EXT4-fs (vda33): resizing', 0.01))
    seen = phone.start()
    check(seen.get('state') in ('grown', 'ok') and int(seen['size']) > 2_300_000_000, seen['text'])
    phone.sound()


def repair(build):
    """Small damage is repaired by -p and large damage by -y."""
    phone = Phone(build, 'repair')
    phone.data()
    phone.start('test.do=keep')
    phone.debugfs('ssv free_blocks_count 5', 'ssv state 2')
    seen = phone.start()
    check((seen.get('state'), seen['keep']) == ('repaired', 'mine') and '-y' not in seen['text'], seen['text'])
    block = run('debugfs', '-R', 'bmap /log 0', phone.at, capture_output=True, text=True).stdout
    with phone.disk.open('r+b') as f:    # a directory that is only noise
        f.seek(BASE + int(block) * 4096)
        f.write(os.urandom(4096))
    phone.debugfs('ssv state 2')
    seen = phone.start()
    check((seen.get('state'), seen['keep']) == ('repaired', 'mine') and 'e2fsck -y 1' in seen['text'], seen['text'])
    phone.sound()


def foreign(build):
    """Data of another system stay as they are, until the owner asks for a reset."""
    phone = Phone(build, 'foreign')
    phone.data(label='userdata')
    before = phone.digest()
    seen = phone.start()
    check((seen.get('state'), seen['failed']) == ('foreign', 'foreign') and seen['/var'].startswith('tmpfs'), seen['text'])
    check(phone.digest() == before, 'the foreign data were changed')
    seen = phone.start('test.do=mark')
    check(seen['mark'] == '0' and phone.mark() and phone.label() == 'userdata', seen['text'])
    seen = phone.start()
    check((seen.get('state'), seen['failed']) == ('reset', '-') and not phone.mark(), seen['text'])
    phone.sound()
    check(phone.start()['state'] == 'ok', 'start after the reset')
    empty = Phone(build, 'empty')
    before = empty.digest()
    check(empty.start()['failed'] == 'foreign' and empty.digest() == before, 'an empty partition was changed')


def broken(build):
    """A file system that can't be repaired is left for the owner to decide."""
    phone = Phone(build, 'broken')
    phone.data()
    with phone.disk.open('r+b') as f:    # all but the first superblock
        f.seek(BASE + 4096)
        f.write(os.urandom(64 << 20))
        for group in (1, 3, 5, 7, 9):
            f.seek(BASE + group * 32768 * 4096)
            f.write(os.urandom(1 << 20))
    with phone.disk.open('r+b') as f:    # and one value that e2fsck refuses
        f.seek(BASE + 1024 + 0x18)
        f.write((2).to_bytes(4, 'little') + (77).to_bytes(4, 'little') + (3).to_bytes(4, 'little'))
    seen = phone.start()
    check(seen.get('state') in ('broken', 'repaired') and seen.get('done'), seen['text'])
    RESULTS['broken'].append(f"ended {seen['state']}")


def reset(build):
    """A factory reset finishes after a cut at any moment."""
    phone = Phone(build, 'reset')
    phone.data()
    phone.start('test.do=keep')
    phone.start('test.do=mark')
    for text, seconds in (('erase', 0), ('make', 0), ('make', 0.02), ('make', 0.05), ('make', 0.1), ('make', 0.3)):
        seen = phone.start(cut=(f'OPENFLIP_DATA {text}', seconds))
        check(seen.get('cut'), seen['text'])
        label, mark = phone.label(), phone.mark()
        RESULTS['reset'].append(f'{text}+{seconds}: label {label or None}, mark {mark}')
        check(mark or label == 'openflip-data', 'nothing says that a reset was going on')
        seen = phone.start('test.do=mark')
        # It had cleared the mark before this start set the next one.
        check((seen.get('state'), seen['keep'], seen['mark']) == ('reset' if mark else 'ok', '-', '0') and phone.mark(), seen['text'])
        phone.sound()
    # The worst moment: the old superblock is gone and the new one isn't there.
    with phone.disk.open('r+b') as f:
        f.seek(BASE)
        f.write(bytes(1 << 20))
        f.seek(BASE + SIZE - 512)
        f.write(MARK.ljust(512, b'\0'))
    seen = phone.start()
    check((seen.get('state'), seen['keep'], seen['failed']) == ('reset', '-', '-') and not phone.mark(), seen['text'])
    phone.sound()
    check(phone.start()['state'] == 'ok', 'start after the reset')


def missing(build):
    """Without a system: one line and a restart, which leads back to the loader."""
    phone = Phone(build, 'missing')
    phone.data()
    with phone.disk.open('r+b') as f:
        f.seek(sim.PARTITIONS['system'][0])
        f.write(bytes(1 << 20))
    seen = phone.start()
    check(seen.get('boot_fail', '').startswith('root ') and seen.get('restart') and not seen.get('done'), seen['text'])
    seen = phone.start('noslot')
    check(seen.get('boot_fail', '').startswith('cmdline ') and seen.get('restart'), seen['text'])
    check(phone.label() == 'openflip-data', 'the data were touched')


class Serial:
    """The part of pyserial that the sender uses, over the guest's relay."""

    def __init__(self, connection, flip=None):
        self.socket, self.flip, self.sent = connection, flip, 0

    def read(self, size):
        if not select.select([self.socket], [], [], 0.1)[0]:
            return b''
        if not (data := self.socket.recv(size)):
            raise OSError('The phone is gone')
        return data

    @property
    def in_waiting(self):
        return bool(select.select([self.socket], [], [], 0)[0])

    def write(self, data):
        data = bytearray(data)
        if self.flip is not None and self.sent <= self.flip < self.sent + len(data):
            data[self.flip - self.sent] ^= 1
        self.sent += len(data)
        self.socket.sendall(data)
        return len(data)


def hello(port):
    line, end = b'', time.monotonic() + 60
    while not line.endswith(b'TEST_SHELL\r\n') and time.monotonic() < end:
        line += port.read(64)
    port.write(b'hello\n')


def over_usb(phone, flip=None, chat=hello):
    payload, shown, problem = phone.build.squashfs, [], []
    server = socket.create_server(('127.0.0.1', 0))
    server.settimeout(120)

    def peer():
        try:
            connection, _ = server.accept()
            port = Serial(connection, flip)
            SENDER['WEB']['transfer'](SENDER['Progress'](port, len(payload), shown.append), payload, wait=60)
            shown.append('mounted')
            if chat:
                chat(port)
        except Exception as error:
            problem.append(f'{type(error).__name__}: {error}')

    thread = threading.Thread(target=peer, daemon=True)
    thread.start()
    words = f'{SENDER["command_line"](payload)} openflip.gauge=none test.port={server.getsockname()[1]} test.do=usb'
    seen = phone.start(words, usb=True)
    thread.join(10)
    server.close()
    return seen, shown, problem


def ram(build):
    """A system over USB, right and with one wrong bit. The disk isn't touched."""
    phone = Phone(build, 'ram')
    phone.data()
    before = phone.digest()
    seen, shown, problem = over_usb(phone)
    check(not problem and 'mounted' in shown and '100%' in shown, (shown, problem, seen['text']))
    check((seen.get('slot'), seen.get('state'), seen['failed']) == ('ram', 'none', '-'), seen['text'])
    check(seen['/var'].startswith('tmpfs') and seen['/'].startswith('squashfs,ro'), seen['text'])
    check(seen.get('console') == 'hello', seen['text'])
    check(phone.digest() == before, 'the disk was changed')
    seen, shown, problem = over_usb(phone, flip=len(build.squashfs) // 2, chat=None)
    check(seen.get('boot_fail') == 'ram Bad message' and seen.get('restart'), seen['text'])
    check(problem == ['ValueError: Handset rejected the RAM runtime'], problem)
    check(phone.digest() == before, 'the disk was changed')


SCENARIOS = {f.__name__: f for f in (normal, grow, repair, foreign, broken, reset, missing, ram)}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('kernel', type=Path)
    parser.add_argument('tools', type=Path)
    parser.add_argument('--updates', type=Path, default=ROOT / 'native/boot', help='where slot-root.c is')
    parser.add_argument('--keep', type=Path, help='leave logs here')
    parser.add_argument('scenario', nargs='*', choices=[[], *SCENARIOS], help='default: all')
    args = parser.parse_args()
    failed = False
    with tempfile.TemporaryDirectory(prefix='openflip-early-') as directory:
        build = Build(args.kernel.resolve(), args.tools.resolve(), args.updates.resolve(), Path(directory))

        def one(name):
            start = time.monotonic()
            try:
                SCENARIOS[name](build)
                return name, None, time.monotonic() - start
            except Exception as error:
                return name, error, time.monotonic() - start

        with ThreadPoolExecutor(2) as pool:
            for name, error, seconds in pool.map(one, args.scenario or SCENARIOS):
                print(f'{"FAIL" if error else "ok  "} {name} ({seconds:.0f} s)', flush=True)
                if error:
                    failed = True
                    print(f'{type(error).__name__}: {str(error)[-3500:]}', flush=True)
        for name, lines in RESULTS.items():
            print(f'  {name}: ' + '; '.join(lines))
        if args.keep:
            args.keep.mkdir(parents=True, exist_ok=True)
            for log in Path(directory).glob('*.log'):
                shutil.copy(log, args.keep)
    if failed:
        raise SystemExit(1)
    print('OPENFLIP_EARLY_OK')


if __name__ == '__main__':
    main()
