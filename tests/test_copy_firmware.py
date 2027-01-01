"""Receiver tests use a fake serial peer with no handset or proprietary data."""
from contextlib import redirect_stdout
from io import BytesIO, StringIO
from pathlib import Path
import runpy
from tempfile import TemporaryDirectory
import unittest
import zlib

copy = runpy.run_path(str(Path(__file__).resolve().parents[1] / 'scripts/copy-firmware.py'))
TOKEN = b'0123456789abcdef' * 2


class Port:
    def __init__(self, second=b'\0\n\r\xff'):
        def frame(data):
            return zlib.crc32(data).to_bytes(4, 'little') + data
        self.input = BytesIO(b'OF2 READY\nOF2 1 22 4\n' + frame(b'\0\n\r\xff')
                             + b'OF2 2 22 4\n' + frame(second) + b'OF2 DONE\n')
        self.read = self.input.read
        self.writes = []

    def write(self, data):
        self.writes.append(data)
        return len(data)


class FirmwareCopy(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.parts = [(22, 'modem', 4)]
        self.enterContext(redirect_stdout(StringIO()))

    def test_scope(self):
        parts = copy['plan']()
        self.assertEqual([i for i, name, size in parts],
                         [2,3,4,5,7,8,9,10,11,12,13,14,17,21,22,24,25,27,28,29,32,30])
        labels = {name for i, name, size in parts}
        self.assertFalse(labels.intersection({'userdata', 'cache', 'keystore', 'devinfo', 'simlock'}))

    def test_round_trip_and_local_tamper(self):
        port = Port()
        copy['receive'](port, self.root, self.parts, TOKEN)
        self.assertEqual(port.writes, [b'OF2 ' + TOKEN, b'+', b'+', b'!'])
        copy['verify'](self.root, self.parts)
        (self.root / 'modem.bin').write_bytes(b'XXXX')
        with self.assertRaises(ValueError):
            copy['verify'](self.root, self.parts)

    def test_disagreement_never_certified(self):
        port = Port(b'XXXX')
        with self.assertRaises(ValueError):
            copy['receive'](port, self.root, self.parts, TOKEN)
        self.assertFalse((self.root / 'SHA256SUMS').exists())
        self.assertEqual(port.writes, [b'OF2 ' + TOKEN, b'+'])

    def test_frame_corruption(self):
        port = Port()
        port.read = BytesIO(b'OF2 READY\nOF2 1 22 4\n' + bytes(8)).read
        with self.assertRaisesRegex(ValueError, 'checksum mismatch'):
            copy['receive'](port, self.root, self.parts, TOKEN)
        self.assertEqual(port.writes, [b'OF2 ' + TOKEN])

    def test_bad_header(self):
        port = Port()
        port.read = BytesIO(b'OF2 READY\nOF2 1 33 4\n').read
        with self.assertRaises(ValueError):
            copy['receive'](port, self.root, self.parts, TOKEN)
        self.assertEqual(list(self.root.iterdir()), [])
