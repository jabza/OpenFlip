"""Offline TA-1168 RAM-loader tests. No images, PyUSB or hardware required."""
from contextlib import nullcontext, redirect_stderr, redirect_stdout
from hashlib import sha256
from importlib.util import module_from_spec, spec_from_file_location
from io import StringIO
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts'
with patch.object(sys, 'path', [str(SCRIPTS), *sys.path]):
    import ram_fastboot as fb
    spec = spec_from_file_location('trial', SCRIPTS / 'boot-loader-ram.py')
    trial = module_from_spec(spec)
    spec.loader.exec_module(trial)


def fixture():
    # Synthetic v0 image with a two-colour test pattern at the symbol offsets.
    qcdt = b'QCDT'.ljust(22528, b'\0')
    data = bytearray(2048 + 182 * 2048 + 2048)
    struct.pack_into('<8s9I', data, 0, b'ANDROID!', 371364, 0x80008000, 1, 0, 0,
                     0, 0, 2048, len(qcdt))
    cmd = b'lk2nd lk2nd.compatible=nokia,beatles lk2nd.display=on'
    data[64:64+len(cmd)] = cmd
    markers = (b'openflip-beatles-diag\0USB FASTBOOT\0oem display-test\0'
               b'Fastboot mode was forced with compile-time flag.')
    data[2048:2048+len(markers)] = markers
    data[323272:344360] = b'\x08\x00' * 2992 + b'\x07\x01' * 7552
    data[344360:344364] = b'\0\0\xff\xff'
    frame = b'\0\0' * (2992 * 8) + b'\xff\xff' * (7552 * 7)
    return bytes(data) + qcdt + b'SEANDROIDENFORCE', qcdt, frame


class Device:
    """Accept only the expected getvars, one validated download and boot."""

    def __init__(self, version, data=None, **changes):
        self.vars = {'lk2nd:version': version, 'lk2nd:compatible': 'nokia,beatles',
                     'lk2nd:model': 'Nokia 2720 Flip', 'lk2nd:panel': 'qcom,mdss_spi_gc9305_v2_qvga_cmd',
                     'partition-size:boot': '0x1874000', 'partition-size:lk2nd': '0x80000',
                     'max-download-size': '0x2000000'}
        self.vars.update(changes)
        self.data = data
        self.writes = []
        self.responses = []
        self.received = bytearray()
        self.loading = False
        self.boot_ack = b'OKAY'

    def write(self, endpoint, packet, timeout):
        self.writes.append(packet)
        if self.loading:
            self.received.extend(packet)
            if self.received == self.data:
                self.loading = False
                self.responses.append(b'OKAY')
        elif packet.startswith(b'getvar:'):
            answer = self.vars[packet[7:].decode()]
            self.responses.extend((b'INFOstatus', b'OKAY' + answer.encode()))
        elif self.data and packet == f'download:{len(self.data):08x}'.encode():
            self.loading = True
            self.responses.append(b'DATA' + packet[9:])
        elif packet == b'boot' and self.received == self.data:
            self.responses.append(self.boot_ack)
        else:
            raise AssertionError(f'Unexpected packet {packet[:32]!r}')
        return len(packet)

    def read(self, endpoint, size, timeout):
        return self.responses.pop(0)

    def session(self):
        return nullcontext((self, 129, 1))


class TestLoaderTrial(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        out = Path(temporary.name)
        root = out / 'nokia-beatles/loader'
        root.mkdir(parents=True)
        self.data, tree, frame = fixture()
        self.image = root / trial.IMAGE
        self.image.write_bytes(self.data)
        self.manifest = root / 'SHA256SUMS'
        digest = sha256(self.data).hexdigest()
        self.manifest.write_text(f'{digest}  {trial.IMAGE}\n')
        self.source = Device(fb.INSTALLED, self.data)
        self.target = Device(fb.BRANDED)
        self.logs = StringIO()
        self.enterContext(redirect_stdout(self.logs))
        self.enterContext(patch.multiple(trial, OUT=out, DIGEST=digest,
                                         QCDT=sha256(tree).hexdigest(),
                                         SPLASH=sha256(frame).hexdigest()))
        self.enterContext(patch.object(trial.time, 'sleep'))
        self.connect = self.enterContext(patch.object(fb, 'connection'))
        self.connect.side_effect = [self.source.session(), self.target.session()]

    def test_default_is_offline(self):
        trial.main([])
        self.connect.assert_not_called()
        self.assertIn('OPENFLIP_LOADER_PREFLIGHT_OK', self.logs.getvalue())
        self.assertNotIn('OPENFLIP_LOADER_RAM_OK', self.logs.getvalue())

    def test_requires_explicit_boot_and_disallows_other_images(self):
        for options in (['--b'], ['--boot', 'other.img']):
            with self.subTest(options=options), redirect_stderr(StringIO()), self.assertRaises(SystemExit):
                trial.main(options)
        self.connect.assert_not_called()

    def test_stale_manifest_or_modified_image_never_opens_usb(self):
        self.manifest.write_text('')
        with self.assertRaisesRegex(ValueError, 'checksum'):
            trial.main(['--boot'])
        bad = self.data[:-1] + b'x'
        self.image.write_bytes(bad)
        self.manifest.write_text(f'{sha256(bad).hexdigest()}  {trial.IMAGE}\n')
        with self.assertRaisesRegex(ValueError, 'approved'):
            trial.main(['--boot'])
        self.connect.assert_not_called()

    def test_wrong_board_art_or_missing_forced_marker(self):
        for needle in (b'QCDT', b'Fastboot mode was forced', b'lk2nd.display=on', b'\x08\x00' * 100):
            with self.subTest(needle=needle[:10]):
                bad = self.data.replace(needle, b'x' * len(needle), 1)
                digest = sha256(bad).hexdigest()
                with patch.object(trial, 'DIGEST', digest), self.assertRaises(ValueError):
                    trial.validate(bad, f'{digest}  {trial.IMAGE}')
        self.connect.assert_not_called()

    def test_source_mismatch_stops_before_download(self):
        for name, value in [('lk2nd:version', fb.BRANDED), ('lk2nd:model', 'Other'),
                            ('lk2nd:compatible', 'other'), ('lk2nd:panel', 'other'),
                            ('partition-size:boot', '0x17f4000'), ('partition-size:lk2nd', '0'),
                            ('max-download-size', '32')]:
            with self.subTest(name=name):
                source = Device(fb.INSTALLED, self.data, **{name: value})
                self.connect.side_effect = [source.session()]
                with self.assertRaises(ValueError):
                    trial.main(['--boot'])
                self.assertTrue(all(p.startswith(b'getvar:') for p in source.writes))

    def test_one_upload_and_fresh_connection(self):
        self.connect.side_effect = [self.source.session(), fb.LoaderNotReady(), self.target.session()]
        trial.main(['--boot'])
        self.assertEqual(self.connect.call_count, 3)
        self.assertEqual(self.source.received, self.data)
        self.assertEqual(self.source.writes.count(b'boot'), 1)
        self.assertTrue(all(p.startswith(b'getvar:') for p in self.target.writes))
        self.assertIn('OPENFLIP_LOADER_RAM_OK', self.logs.getvalue())

    def test_old_loader_or_second_split_is_not_success(self):
        for name, value in [('lk2nd:version', fb.INSTALLED), ('lk2nd:model', 'Other'),
                            ('lk2nd:panel', 'other'), ('partition-size:boot', '0x17f4000'),
                            ('partition-size:lk2nd', '0')]:
            with self.subTest(name=name):
                source = Device(fb.INSTALLED, self.data)
                target = Device(fb.BRANDED, **{name: value})
                self.connect.side_effect = [source.session(), target.session()]
                with self.assertRaises(ValueError):
                    trial.main(['--boot'])
                self.assertEqual(source.writes.count(b'boot'), 1)
                self.assertNotIn('OPENFLIP_LOADER_RAM_OK', self.logs.getvalue())

    def test_no_replay_when_boot_ack_lost(self):
        self.source.boot_ack = b''
        with self.assertRaises(ValueError):
            trial.main(['--boot'])
        self.assertEqual(self.connect.call_count, 1)
        self.assertEqual(self.source.writes.count(b'boot'), 1)

    def test_abort_on_wrong_data_length(self):
        read = self.source.read

        def corrupt_length(*args):
            reply = read(*args)
            return b'DATA00000010' if reply.startswith(b'DATA') else reply

        with patch.object(self.source, 'read', corrupt_length), self.assertRaisesRegex(ValueError, 'length'):
            trial.main(['--boot'])
        self.assertFalse(self.source.received)
        self.assertNotIn(b'boot', self.source.writes)

    def test_bounded_wait_with_no_replay(self):
        self.connect.side_effect = [self.source.session()] + [fb.LoaderNotReady()] * 30
        with self.assertRaisesRegex(SystemExit, 'Power-cycle'):
            trial.main(['--boot'])
        self.assertEqual(self.source.writes.count(b'boot'), 1)
        self.assertNotIn('OPENFLIP_LOADER_RAM_OK', self.logs.getvalue())


if __name__ == '__main__':
    unittest.main()
