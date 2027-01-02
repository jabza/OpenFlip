"""The PC side of the decoder's RAM test, with a simulated phone."""
from pathlib import Path
import runpy
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
tool = runpy.run_path(str(ROOT / 'scripts/decoder-ram.py'))
LOG = [b'1 hello 1', b'2 step iommu', b'3 ok iommu', b'9 pass', b'9 end']


class Phone:
    """Gives the bytes in small parts. Then nothing, or the cable is out."""

    def __init__(self, data, gone=False):
        self.data, self.gone, self.time, self.written = data, gone, 0, b''

    def read(self, size):
        self.time += 0.1
        part, self.data = self.data[:7], self.data[7:]
        if not part and self.gone:
            raise OSError('gone')
        return part

    def write(self, data):
        self.written += data
        return len(data)

    def now(self):
        return self.time


def sent(lines):
    return b''.join(b'OPENFLIP_DECODER ' + line + b'\r\r\n' for line in lines)


class DecoderRam(unittest.TestCase):
    def follow(self, data, gone=False):
        phone, shown = Phone(data, gone), []
        lines, complete = tool['follow'](phone, shown.append, phone.now)
        self.assertEqual(lines, shown)
        self.assertEqual(phone.written, b'GO\n')
        return lines, complete, tool['verdict'](lines, complete)

    def test_shows_each_line_once(self):
        lines, complete, result = self.follow(sent(LOG) + sent(LOG) + sent([b'off']))
        self.assertEqual(lines, [line.decode() for line in LOG])
        self.assertTrue(complete and result.startswith('PASS'))

    def test_late_reader_gets_all(self):
        lines, _, result = self.follow(b'ommu\r\n' + sent(LOG[3:]) + sent(LOG) + sent([b'off']))
        self.assertEqual(sorted(lines), sorted(line.decode() for line in LOG))
        self.assertTrue(result.startswith('PASS'))

    def test_names_the_step_that_hung(self):
        for gone in (False, True):
            lines, complete, result = self.follow(sent(LOG[:2]), gone)
            self.assertFalse(complete)
            self.assertEqual(result, 'FAIL: the phone went silent after "step iommu"')

    def test_names_the_failure(self):
        _, _, result = self.follow(sent([b'1 hello 1', b'5 fail decoder its driver gave up', b'5 end', b'off']))
        self.assertEqual(result, 'FAIL: decoder its driver gave up')

    def test_ignores_other_text(self):
        lines, _, _ = self.follow(b'\xff\0AT\r\n' + b'x' * 5000 + b'\n' + sent(LOG) + sent([b'off']))
        self.assertEqual(lines, [line.decode() for line in LOG])


if __name__ == '__main__':
    unittest.main()
