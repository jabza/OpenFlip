"""Exercise the Windows sender protocol against the Linux RAM receiver over a PTY."""
from hashlib import sha256
import os
from pathlib import Path
import pty
import runpy
import select
import subprocess
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
sender = runpy.run_path(str(ROOT / 'scripts/send-web-runtime.py'))
# Include all byte values to catch any unwanted terminal line conversions.
PAYLOAD = b'hsqs' + (bytes(range(256)) * 4096)[4:]
SHA = sha256(PAYLOAD).hexdigest()


class Port:
    def __init__(self, fd):
        self.fd = fd

    @property
    def in_waiting(self):
        return bool(select.select([self.fd], [], [], 0)[0])

    def read(self, count):
        return os.read(self.fd, count) if select.select([self.fd], [], [], .1)[0] else b''

    def write(self, data):
        if not select.select([], [self.fd], [], 2)[1]:
            raise TimeoutError('Receiver stalled')
        # Force both header and data fragmentation.
        return os.write(self.fd, data[:19 if len(data) < 200 else 1031])


class ReceiverTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.build = Path(temp.name)
        (cls.build / 'web-ram-config.h').write_text(
            f'#define OPENFLIP_WEB_BYTES {len(PAYLOAD)}\n#define OPENFLIP_WEB_SHA256 "{SHA}"\n')
        cls.exe = cls.build / 'receiver'
        subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-Os', '-I', cls.build,
                        '-DOPENFLIP_WEB_RAM', '-DVADC_ROOT="supplies"', '-DPOWER_SUPPLY_ROOT="supplies"',
                        ROOT / 'tests/web-ram.c', ROOT / 'native/probe/voltage.c',
                        ROOT / 'native/power.c', '-o', cls.exe], check=True)

    def setUp(self):
        source = self.build / 'supplies/pm8916-bms-vm'
        source.mkdir(exist_ok=True, parents=True)
        (source / 'type').write_text('Battery\n')
        self.voltage = source / 'voltage_now'
        self.voltage.write_text('4150200\n')
        usb = self.build / 'supplies/pm8916-lbc-chgr'
        usb.mkdir(exist_ok=True)
        (usb / 'type').write_text('USB\n')
        (usb / 'online').write_text('1\n')
        self.adc = self.build / 'supplies/iio:device0'
        self.adc.mkdir(exist_ok=True)
        for n, label in [(6, 'VBAT_SNS'), (9, 'REF_625MV'), (10, 'REF_1250MV'),
                         (14, 'GND_REF'), (15, 'VDD_VADC')]:
            (self.adc / f'in_voltage{n}_label').write_text(label + '\n')
        for n, raw in [(6, 38976), (9, 30976), (10, 37376)]:
            (self.adc / f'in_voltage{n}_raw').write_text(f'{raw}\n')
        master, slave = pty.openpty()
        self.port = Port(master)
        self.proc = subprocess.Popen([self.exe, 'reject-mount' if self._testMethodName ==
                                     'test_rejected_mount' else 'ok'], cwd=self.build,
                                     stdin=slave, stdout=subprocess.PIPE)
        os.close(slave)
        self.addCleanup(self.cleanup)

    def cleanup(self):
        if self.port.fd >= 0:
            os.close(self.port.fd)
        if self.proc.poll() is None:
            self.proc.kill()
        self.proc.communicate()

    def check_result(self, status, sealed):
        out, _ = self.proc.communicate(timeout=3)
        self.assertEqual(self.proc.returncode, status)
        self.assertEqual(out, b'OPENFLIP_WEB_SEALED\n' if sealed else b'')

    def start_transfer(self):
        end = time.monotonic() + 3
        self.assertEqual(sender['response'](self.port, end),
                         f'OPENFLIP_WEB_READY {len(PAYLOAD)} {SHA}\r\n'.encode())
        sender['write_all'](self.port, f'OPENFLIP_WEB_SEND {len(PAYLOAD)} {SHA}\n'.encode(), end)
        self.assertEqual(sender['response'](self.port, end), b'OPENFLIP_WEB_GO\r\n')
        return end

    def test_sender(self):
        sender['transfer'](self.port, PAYLOAD, wait=3)
        self.check_result(0, True)

    def test_repeated_offer(self):
        self.assertTrue(sender['response'](self.port, time.monotonic() + 3).startswith(b'OPENFLIP_WEB_READY '))
        sender['transfer'](self.port, PAYLOAD, wait=3)
        self.check_result(0, True)

    def test_wrong_request(self):
        end = time.monotonic() + 3
        sender['response'](self.port, end)
        sender['write_all'](self.port, b'OPENFLIP_WEB_SEND 1 X\n', end)
        with self.assertRaisesRegex(ValueError, 'rejected'):
            sender['response'](self.port, end)
        self.check_result(1, False)

    def test_corruption(self):
        end = self.start_transfer()
        sender['write_all'](self.port, PAYLOAD[:-1] + b'X', end)
        with self.assertRaisesRegex(ValueError, 'rejected'):
            sender['response'](self.port, end)
        self.check_result(1, False)

    def test_disconnect(self):
        end = self.start_transfer()
        sender['write_all'](self.port, PAYLOAD[:200], end)
        os.close(self.port.fd)
        self.port.fd = -1
        self.check_result(1, False)

    def test_high_voltage(self):
        self.voltage.write_text('4400001\n')
        with self.assertRaisesRegex(ValueError, '4400001'):
            sender['transfer'](self.port, PAYLOAD, wait=3)
        self.check_result(1, False)

    def test_vadc_high_during_transfer(self):
        end = self.start_transfer()
        (self.adc / 'in_voltage6_raw').write_text('39976\n')
        sender['write_all'](self.port, PAYLOAD, end)
        with self.assertRaisesRegex(ValueError, 'power check'):
            sender['response'](self.port, end)
        self.check_result(1, False)

    def test_missing_reference(self):
        (self.adc / 'in_voltage9_raw').unlink()
        with self.assertRaisesRegex(ValueError, 'power check'):
            sender['transfer'](self.port, PAYLOAD, wait=3)
        self.check_result(1, False)

    def test_unknown_voltage(self):
        self.voltage.unlink()
        with self.assertRaisesRegex(ValueError, 'unavailable'):
            sender['transfer'](self.port, PAYLOAD, wait=3)
        self.check_result(1, False)

    def test_voltage_after_handshake(self):
        end = self.start_transfer()
        self.voltage.write_text('4410000\n')
        sender['write_all'](self.port, PAYLOAD, end)
        with self.assertRaisesRegex(ValueError, '4410000'):
            sender['response'](self.port, end)
        self.check_result(1, False)

    def test_rejected_mount(self):
        with self.assertRaisesRegex(ValueError, 'rejected'):
            sender['transfer'](self.port, PAYLOAD, wait=3)
        self.check_result(1, True)


if __name__ == '__main__':
    unittest.main()
