"""The sender for a handset test system, with a simulated phone."""
from hashlib import sha256
from pathlib import Path
import runpy
from tempfile import TemporaryDirectory
import unittest

ROOT = Path(__file__).resolve().parents[1]
sender = runpy.run_path(str(ROOT / 'scripts/send-root.py'))
PAYLOAD = b'hsqs' + bytes(8 * 65536 - 4)
IDENTITY = f'{len(PAYLOAD)} {sha256(PAYLOAD).hexdigest()}'.encode()


class Port:
    def __init__(self, last=b'OPENFLIP_WEB_OK\r\n', identity=IDENTITY):
        self.queue, self.last, self.written = bytearray(b'OPENFLIP_WEB_READY ' + identity + b'\r\n'), last, bytearray()

    in_waiting = 0

    def read(self, size):
        data, self.queue = bytes(self.queue[:size]), self.queue[size:]
        return data

    def write(self, data):
        self.written += data
        request = b'OPENFLIP_WEB_SEND ' + IDENTITY + b'\n'
        if self.written == request:
            self.queue += b'OPENFLIP_WEB_GO\r\n'
        if self.written == request + PAYLOAD:
            self.queue += self.last
        return len(data)


class SendRoot(unittest.TestCase):
    def transfer(self, port):
        shown = []
        sender['WEB']['transfer'](sender['Progress'](port, len(PAYLOAD), shown.append), PAYLOAD, wait=1)
        return shown

    def test_sends_all_and_shows_progress(self):
        shown = self.transfer(Port())
        self.assertEqual(shown[-1], '100%')
        self.assertEqual(len(shown), len(set(shown)))

    def test_refusal_and_other_system(self):
        with self.assertRaisesRegex(ValueError, 'rejected'):
            self.transfer(Port(last=b'OPENFLIP_WEB_FAIL\r\n'))
        other = Port(identity=IDENTITY[:-1] + b'x')
        with self.assertRaisesRegex(ValueError, 'did not request'):
            self.transfer(other)
        self.assertFalse(other.written)

    def test_file_and_command_line(self):
        with TemporaryDirectory() as directory:
            path = Path(directory) / 'root.squashfs'
            path.write_bytes(PAYLOAD)
            self.assertEqual(sender['load_root'](path), PAYLOAD)
            for bad in (PAYLOAD[:-1], b'x' + PAYLOAD[1:], b''):
                path.write_bytes(bad)
                with self.assertRaises(ValueError):
                    sender['load_root'](path)
        self.assertEqual(sender['command_line'](PAYLOAD), f'openflip.ram={sha256(PAYLOAD).hexdigest()},{len(PAYLOAD)}')


if __name__ == '__main__':
    unittest.main()
