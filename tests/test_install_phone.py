"""Run the USB installer against lk2nd's flash rules and a disposable disk,
then let the real loader code start the result."""
from contextlib import nullcontext, redirect_stderr, redirect_stdout
from hashlib import sha256
from importlib.util import module_from_spec, spec_from_file_location
from io import StringIO
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

TESTS = Path(__file__).resolve().parent
with patch.object(sys, 'path', [str(TESTS.parent / 'scripts'), str(TESTS), *sys.path]):
    import ram_fastboot as fb
    import slot_store as sim
    import test_loader_slot
    spec = spec_from_file_location('install', TESTS.parent / 'scripts/install-phone.py')
    install = module_from_spec(spec)
    spec.loader.exec_module(install)

RELEASE = 100000099


class Phone:
    """getvar, download, flash and boot as in lk2nd's aboot.c."""

    def __init__(self, disk, version=fb.INSTALLED):
        self.disk, self.version = disk, version
        self.sizes = {name: size for name, (_, size) in sim.PARTITIONS.items()}
        self.starts = {name: start for name, (start, _) in sim.PARTITIONS.items()}
        self.starts['lk2nd'], self.sizes['lk2nd'] = self.starts['boot'], 512 << 10
        self.starts['boot'] += 512 << 10
        self.sizes['boot'] -= 512 << 10
        self.answers, self.flashed, self.booted = [], [], None
        self.expect, self.data = 0, bytearray()
        self.stop_after = None

    def write(self, endpoint, packet, timeout):
        if self.expect:
            self.data += packet
            self.expect -= len(packet)
            if not self.expect:
                self.answers.append(b'OKAY')
            return len(packet)
        command, _, name = packet.decode().partition(':')
        if command == 'getvar':
            known = {'lk2nd:version': self.version, 'lk2nd:compatible': 'nokia,beatles',
                     'lk2nd:model': 'Nokia 2720 Flip', 'lk2nd:panel': 'qcom,mdss_spi_gc9305_v2_qvga_cmd',
                     'max-download-size': '0x2000000'}
            if name.startswith('partition-size:'):
                known[name] = hex(self.sizes[name[15:]])
            self.answers.append(b'OKAY' + known[name].encode())
        elif command == 'download':
            self.expect, self.data = int(name, 16), bytearray()
            self.answers.append(b'DATA' + name.encode())
        elif command == 'flash':
            if self.stop_after == len(self.flashed):
                raise OSError('unplugged')
            self.flash(name, bytes(self.data))
            self.flashed.append(name)
            self.answers.append(b'OKAY')
        elif command == 'boot':
            self.booted = bytes(self.data)
            self.answers.append(b'OKAY')
        else:
            raise AssertionError(packet)
        return len(packet)

    def read(self, endpoint, size, timeout):
        return self.answers.pop(0)

    def put(self, name, offset, data):
        assert offset + len(data) <= self.sizes[name]
        self.disk.seek(self.starts[name] + offset)
        self.disk.write(data)
        self.disk.flush()

    def flash(self, name, data):
        magic, major, _, header, chunk, block, total, chunks, _ = struct.unpack_from('<I4H4I', data)
        if magic != 0xed26ff3a:
            self.put(name, 0, data)
            return
        assert (major, header, chunk) == (1, 28, 12) and total * block <= self.sizes[name]
        at, done = 28, 0
        for _ in range(chunks):
            kind, _, count, size = struct.unpack_from('<2H2I', data, at)
            at += 12
            if kind == 0xcac1:
                assert size == 12 + count * block
                self.put(name, done * block, data[at:at+count*block])
                at += count * block
            else:
                assert kind == 0xcac3 and size == 12
            done += count
        assert done == total and at == len(data)


@unittest.skipUnless(sys.platform.startswith('linux'), 'Run the native tests in Linux or WSL')
class InstallPhone(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(directory.cleanup)
        cls.loader = test_loader_slot.compile_loader(Path(directory.name))

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.out = Path(temporary.name)
        self.root = b'hsqs' + os.urandom(20 * sim.MIB + 100)
        self.boot = b'ANDROID!' + os.urandom(3 * sim.MIB)
        install.empty_data(self.out / 'data.img')
        about = {'version': '1.0.0', 'release': RELEASE, 'build': 'a' * 40}
        for name, data in (('root.img', self.root), ('boot.img', self.boot)):
            (self.out / name).write_bytes(data)
        for name in install.FILES:
            about[name] = sha256((self.out / name).read_bytes()).hexdigest()
        (self.out / 'release.json').write_text(json.dumps(about))
        self.disk = (self.out / 'disk').open('w+b')
        self.addCleanup(self.disk.close)
        self.disk.truncate(sim.DISK_BYTES)
        for name, (start, size) in sim.PARTITIONS.items():   # a mark at both ends of every partition
            for at in (start, start + size - 16):
                self.disk.seek(at)
                self.disk.write(name.encode().ljust(16, b'.'))
        self.phone = Phone(self.disk)
        self.enterContext(redirect_stdout(StringIO()))
        self.enterContext(patch.object(install, 'normal_loader', lambda directory: b'ANDROID!new loader'.ljust(4096, b'n')))
        self.enterContext(patch.object(fb, 'connection', lambda: nullcontext((self.phone, 129, 1))))

    def start(self):
        offsets = [str(sim.PARTITIONS[name][0]) for name in ('system', 'cache')]
        return subprocess.run([self.loader, self.out / 'disk', *offsets, str(200 * sim.MIB), '0', '0', '0'],
                              capture_output=True, text=True)

    def untouched(self, *changed):
        for name, (start, size) in sim.PARTITIONS.items():
            for at in (start, start + size - 16):
                self.disk.seek(at)
                if name not in changed:
                    self.assertEqual(self.disk.read(16), name.encode().ljust(16, b'.'))

    def test_installed_release_starts(self):
        install.main(['write', str(self.out), '--erase-kaios'])
        run = self.start()
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertEqual(run.stdout, f'{sim.address("boot", 0, 0, 1)} openflip.slot=a openflip.release={RELEASE}')
        self.disk.seek(sim.address('root', 0, 0, 1))
        self.assertEqual(self.disk.read(len(self.root)), self.root)
        self.assertTrue(self.phone.booted.startswith(b'ANDROID!new loader'))
        self.untouched('system', 'cache', 'userdata')
        install.main(['loader', str(self.out)])
        self.assertEqual(self.phone.flashed[-1], 'lk2nd')
        self.disk.seek(sim.PARTITIONS['boot'][0])
        self.assertEqual(self.disk.read(18), b'ANDROID!new loader')

    def test_userdata_starts_empty_and_grows(self):
        install.main(['write', str(self.out), '--erase-kaios'])
        start, size = sim.PARTITIONS['userdata']
        partition = self.out / 'userdata'
        self.disk.seek(start)
        with partition.open('wb') as f:
            f.write(self.disk.read(64 * sim.MIB))
            f.truncate(size)
        for command in (['e2fsck', '-fn'], ['resize2fs'], ['e2fsck', '-fn']):
            subprocess.run([*command, partition], check=True, capture_output=True)
        about = subprocess.run(['dumpe2fs', '-h', partition], check=True, capture_output=True, text=True).stdout
        self.assertRegex(about, r'volume name: +openflip-data\n')
        self.assertRegex(about, rf'Block count: +{size // 4096}\n')

    def test_video_firmware_comes_from_the_backup(self):
        backup, data = self.out / 'backup', self.out / 'data.img'
        (backup / 'kaios/etc/firmware').mkdir(parents=True)
        firmware = b'\x7fELF' + os.urandom(658_092)

        def save(contents):
            (backup / 'kaios/etc/firmware/venus.mbn').write_bytes(contents)
            (backup / 'system.bin').unlink(missing_ok=True)
            subprocess.run(['mkfs.ext4', '-q', '-d', backup / 'kaios', backup / 'system.bin', '8M'], check=True, capture_output=True)

        empty = data.read_bytes()
        save(b'something else' * 1000)
        with self.assertRaisesRegex(ValueError, 'No /etc/firmware/venus.mbn'):
            install.video_firmware(backup, data)
        self.assertEqual(data.read_bytes(), empty)
        save(firmware)
        install.video_firmware(backup, data)
        self.assertEqual(install.read_file(data, '/lib/openflip/firmware/venus.mbn'), firmware)
        for name, kind in (('/lib/openflip/firmware/venus.mbn', 'regular +Mode: +0600'), ('/lib/openflip', 'directory +Mode: +0755')):
            about = subprocess.run(['debugfs', '-R', f'stat {name}', data], capture_output=True, text=True).stdout
            self.assertRegex(about, kind)
            self.assertRegex(about, r'User: +0 +Group: +0 ')

    def test_backup_is_checked_whole(self):
        backup = self.out / 'backup'
        backup.mkdir()
        parts = (2, 'tunning', 8192), (3, 'modemst1', 4096)
        contents = {name + '.bin': os.urandom(size) for _, name, size in parts}

        def check():
            with redirect_stdout(StringIO()) as said:
                install.check_backup(backup, parts)
            return said.getvalue()

        for name, data in contents.items():
            (backup / name).write_bytes(data)
        (backup / 'SHA256SUMS').write_text(''.join(f'{sha256(data).hexdigest()}  {name}\n' for name, data in contents.items()))
        self.assertIn('tunning, modemst1', check())
        (backup / 'tunning.bin').write_bytes(contents['tunning.bin'][:-1] + bytes([contents['tunning.bin'][-1] ^ 1]))
        with self.assertRaisesRegex(ValueError, 'checksum'):
            check()
        (backup / 'tunning.bin').write_bytes(contents['tunning.bin'][:-1])
        with self.assertRaisesRegex(ValueError, 'size'):
            check()
        (backup / 'tunning.bin').unlink()
        with self.assertRaises(FileNotFoundError):
            check()

    def test_installing_again_can_keep_the_data(self):
        install.main(['write', str(self.out), '--keep-data'])
        self.assertEqual(self.start().returncode, 0)
        self.untouched('system', 'cache')

    def test_unplugged_at_any_write_waits_in_fastboot(self):
        install.main(['write', str(self.out), '--erase-kaios'])
        total = len(self.phone.flashed)
        for stop in range(1, total - 1):
            self.phone = Phone(self.disk)
            self.phone.stop_after = stop
            with self.assertRaises(OSError):
                install.main(['write', str(self.out), '--erase-kaios'])
            # One old record is left only after the first write, with nothing else changed yet.
            self.assertEqual(self.start().returncode, 0 if stop == 1 else 1, stop)
        self.assertEqual(total, 11)

    def test_refuses_without_consent_or_with_changed_files(self):
        for consent in ([], ['--erase-kaios', '--keep-data']):
            with redirect_stderr(StringIO()), self.assertRaises(SystemExit):
                install.main(['write', str(self.out), *consent])
        (self.out / 'root.img').write_bytes(self.root[:-1] + b'x')
        with self.assertRaisesRegex(ValueError, 'changed since prepare'):
            install.main(['write', str(self.out), '--erase-kaios'])
        self.assertFalse(self.phone.flashed)

    def test_prepare_asks_for_the_backup(self):
        with redirect_stderr(StringIO()) as said, self.assertRaises(SystemExit):
            install.main(['prepare', 'bundle', 'loader', str(self.out / 'new'), '--keyring', 'certificate'])
        self.assertIn('--backup', said.getvalue())

    def test_refuses_another_phone_or_partition_map(self):
        self.phone.sizes['cache'] -= 512
        with self.assertRaisesRegex(ValueError, 'cache partition'):
            install.main(['write', str(self.out), '--erase-kaios'])
        self.phone = Phone(self.disk, fb.NORMAL)
        with self.assertRaisesRegex(ValueError, 'loader version'):
            install.main(['loader', str(self.out)])
        self.assertFalse(self.phone.flashed)


if __name__ == '__main__':
    unittest.main()
