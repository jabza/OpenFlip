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

    def test_report(self):
        """A shell that echoes, with a line of the guard in between, and a phone that leaves at the end."""
        class Shell:
            def __init__(self, asked=0):
                self.queue, self.asked = b'', asked

            def read(self, size):
                if not self.queue and self.asked > len(sender['FIRST']) + len(sender['LAST']):
                    raise OSError('gone')
                data, self.queue = self.queue[:7], self.queue[7:]
                return data

            def write(self, data):
                line = data.decode().strip()
                self.queue += line.encode() + b'\r\n'
                if line:
                    self.asked += 1
                    self.queue += b'OPENFLIP_GUARD 560 s, 3900 mV\r\n' + (
                        b'590.12 800.00' if 'uptime' in line else b'\x1b[32mfine\x1b[0m') + b'\r\nEND0\r\n'
                self.queue += b'openflip# '
                return len(data)

        shown = []
        with TemporaryDirectory() as directory:
            path = Path(directory) / 'report.txt'
            answers = sender['Report'](Shell(), path, shown.append).follow(settle=0)
            kept = path.read_text()
        self.assertEqual(set(answers), {*sender['FIRST'], *sender['LAST']})
        self.assertTrue(all('fine' in answer or '590.12' in answer for answer in answers.values()), answers)
        self.assertIn('fine', shown)
        self.assertEqual(kept.count('END0'), len(sender['FIRST']) + len(sender['LAST']) + 1)
        self.assertIn('left the cable', shown[-1])


if __name__ == '__main__':
    unittest.main()
