"""Synthetic VADC serial streams only. No pyserial, discovery or handset needed."""
from contextlib import redirect_stderr, redirect_stdout
from importlib.util import module_from_spec, spec_from_file_location
from io import BytesIO, StringIO
from pathlib import Path
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

spec = spec_from_file_location('watch_vadc', Path(__file__).resolve().parents[1] / 'scripts/watch-vadc.py')
watch = module_from_spec(spec)
spec.loader.exec_module(watch)

BEGIN = b'OPENFLIP_VADC_BEGIN\r\n'
ROW = b'OPENFLIP_VADC 4320000 38976 30976 37376\n'
DONE = b'OPENFLIP_VADC_DONE\r\r\n'
USB = SimpleNamespace(vid=0x1d6b, pid=0x0104, device='COM12')
OTHER = SimpleNamespace(vid=0x1d6b, pid=0x0105, device='COM3')


class Port(BytesIO):
    def write(self, data):
        raise AssertionError('Listener attempted a write')


class WatchTest(unittest.TestCase):
    def setUp(self):
        self.out, self.err = StringIO(), StringIO()
        self.enterContext(redirect_stderr(self.err))
        self.enterContext(redirect_stdout(self.out))
        self.clock = 0

    def now(self):
        self.clock += .001
        return self.clock

    def capture(self, data):
        port = Port(data)
        opened = Mock(return_value=port)
        try:
            return watch.listen(lambda: [OTHER, USB], opened, wait=3, now=self.now)
        finally:
            opened.assert_called_once_with('COM12', 115200, timeout=0.1)
            self.assertTrue(port.closed)

    def test_complete_and_late_open(self):
        for prefix in (BEGIN, b'', b'ADC_BEGIN\n', b'30976 37376\r\n'):
            with self.subTest(prefix=prefix):
                self.assertEqual(self.capture(prefix + ROW + DONE), [ROW.decode().strip()])
        self.assertIn('vadc_uv=4218750', self.err.getvalue())

    def test_complete_batch_bound(self):
        self.assertEqual(len(self.capture(BEGIN + ROW * 12 + DONE)), 12)
        with self.assertRaisesRegex(ValueError, 'Too many'):
            self.capture(BEGIN + ROW * 13 + DONE)

    def test_no_success_without_done_or_data(self):
        for data in (b'', BEGIN + ROW, ROW + DONE[:-1]):
            with self.subTest(data=data), self.assertRaises(TimeoutError):
                self.capture(data)
        with self.assertRaisesRegex(ValueError, 'No VADC samples'):
            self.capture(BEGIN + DONE)

    def test_reject_bad_data_even_after_good_sample(self):
        for row in (BEGIN, b'OPENFLIP_VADC\n', b'x' * 97, b'OPENFLIP_VADC_STOP 0\n',
                    ROW.replace(b'38976', b'24576'), ROW.replace(b'37376', b'30976'),
                    ROW.replace(b'4320000', b'4320001'), ROW.replace(b'4320000', b'-1'),
                    ROW.replace(b'38976', b'43008'), ROW.rstrip() + b' extra\n'):
            with self.subTest(row=row), self.assertRaises(ValueError):
                self.capture(BEGIN + ROW + row + DONE)

    def test_out_of_range_and_stop(self):
        for row, message in ((ROW.replace(b'4320000', b'4410000'), 'VM-BMS'),
                             (ROW.replace(b'4320000', b'3300000'), 'VM-BMS'),
                             (ROW.replace(b'38976', b'39976'), 'VADC outside'),
                             (b'OPENFLIP_VADC_STOP 2\r\n', 'code 2')):
            with self.subTest(row=row), self.assertRaisesRegex(ValueError, message):
                self.capture(ROW + row + DONE)

    def test_port_validation(self):
        self.assertIsNone(watch.select_port([OTHER]))
        for ports in ([USB, USB], [SimpleNamespace(vid=USB.vid, pid=USB.pid, device='COM0')],
                      [SimpleNamespace(vid=USB.vid, pid=USB.pid, device='COM4\n')]):
            with self.subTest(ports=ports), self.assertRaises(ValueError):
                watch.listen(lambda: ports, self.fail, 1)
        with self.assertRaises(TimeoutError):
            watch.listen(lambda: [OTHER], self.fail, 1, now=self.now, sleep=lambda _: None)
        for timeout in (0, 301):
            with self.assertRaises(ValueError):
                watch.listen(self.fail, self.fail, timeout)

    def test_explicit_listening_and_clean_log(self):
        with self.assertRaises(SystemExit):
            watch.main([])
        serial = SimpleNamespace(Serial=Mock(return_value=Port(ROW + DONE)))
        tools = SimpleNamespace(list_ports=SimpleNamespace(comports=lambda: [USB]))
        with patch.dict(sys.modules, {'serial': serial, 'serial.tools': tools}), \
             patch.object(sys, 'platform', 'win32'), patch.object(sys, 'path', list(sys.path)):
            watch.main(['--listen', '--wait', '1'])
        self.assertEqual(self.out.getvalue(), ROW.decode())
        self.assertIn('OPENFLIP_VADC_DONE samples=1', self.err.getvalue())


if __name__ == '__main__':
    unittest.main()
