"""Simulated ACM peer, no device discovery or pyserial needed."""
from contextlib import redirect_stderr, redirect_stdout
from hashlib import sha256
from importlib.util import module_from_spec, spec_from_file_location
from io import StringIO
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

SCRIPT = Path(__file__).resolve().parents[1] / 'scripts/send-web-runtime.py'
spec = spec_from_file_location('sender', SCRIPT)
sender = module_from_spec(spec)
spec.loader.exec_module(sender)
sys.path.insert(0, str(SCRIPT.parent))
import saved_wifi

PAYLOAD = b'hsqs' + (bytes(range(256)) * 512)[4:]
DIGEST = sha256(PAYLOAD).hexdigest()
IDENTITY = f'{len(PAYLOAD)} {DIGEST}'.encode('ascii')
READY = b'OPENFLIP_WEB_READY ' + IDENTITY + b'\r\n'
SEND = b'OPENFLIP_WEB_SEND ' + IDENTITY + b'\n'
GO = b'OPENFLIP_WEB_GO\r\n'
OK = b'OPENFLIP_WEB_OK\r\n'
POWER = b'OPENFLIP_POWER 1 1 -2147483648 4482000 0 0 0 0 1 540000\n'


class Peer:
    def __init__(self, ready=READY, grant=GO, result=OK, limit=65536):
        self.queue = bytearray(ready)
        self.grant = grant
        self.result = result
        self.limit = limit
        self.written = bytearray()
        self.reads = 0

    @property
    def in_waiting(self):
        return len(self.queue)

    def read(self, size):
        self.reads += 1
        if self.reads % 11 == 0:
            return b''  # intermittent serial read timeouts
        data = bytes(self.queue[:size])
        del self.queue[:size]
        return data

    def write(self, data):
        count = min(self.limit, len(data))
        self.written.extend(data[:count])
        if self.written == SEND:
            self.queue.extend(self.grant)
        elif len(self.written) == len(SEND) + len(PAYLOAD):
            self.queue.extend(self.result)
        return count


class RuntimeTests(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(TemporaryDirectory()))
        self.file = self.root / 'usr.squashfs'
        self.file.write_bytes(PAYLOAD)
        self.checksum = self.root / 'usr.squashfs.sha256'
        self.checksum.write_text(DIGEST + '  usr.squashfs\n', 'ascii')
        self.enterContext(patch.object(sender, 'BUILD', self.root))
        self.enterContext(redirect_stdout(StringIO()))
        self.send = self.enterContext(patch.object(sender, 'send'))

    def test_offline_by_default(self):
        sender.main([])
        self.send.assert_not_called()
        sender.main(['--send', '--wait', '80'])
        self.send.assert_called_once_with(PAYLOAD, 80, False, wifi=False, screens=None, saved=None)
        sender.main(['--send', '--watch'])
        self.send.assert_called_with(PAYLOAD, 60, True, wifi=False, screens=None, saved=None)

    def test_wifi_only_writes_utc_once(self):
        port = Peer(ready=b'OPENFLIP_WIFI_CLOCK\nOPENFLIP_WIFI_CLOCK\nOPENFLIP_WIFI 5 3 0\n')
        with patch.object(sender.time, 'time', return_value=1798824249), self.assertRaisesRegex(ValueError, 'Wi-Fi'):
            sender.watch(port, wifi=True)
        self.assertEqual(port.written, b'OPENFLIP_UTC 1798824249\n')

    def test_wifi_clock_request_coalesced_with_mount_ack(self):
        rows = (b'OPENFLIP_WIFI 8 1 0\nOPENFLIP_WIFI 6 1 0\n'
                b'OPENFLIP_WIFI 0 0 0\nOPENFLIP_WIFI 7 0 0\n'
                b'OPENFLIP_RAM nokia-beatles modules_failed=0 display=1 key_presses=0 switches=0 remaining=1\n')
        port = Peer(result=OK + b'OPENFLIP_WIFI_CLOCK\n' + rows)
        sender.transfer(port, PAYLOAD)
        with patch.object(sender.time, 'time', return_value=1798824249), redirect_stdout(StringIO()) as output:
            sender.watch(port, wifi=True)
        self.assertEqual(output.getvalue().splitlines(), rows.decode().splitlines())
        self.assertEqual(port.written, SEND + PAYLOAD + b'OPENFLIP_UTC 1798824249\n')

    def test_watch_after_mount(self):
        rows = (b'OPENFLIP_WIKI 1 1 2 2345\nOPENFLIP_VADC 4320900 39431 31122 37496\r\n'
                b'OPENFLIP_RAM nokia-beatles modules_failed=0 display=1 key_presses=0 switches=0 remaining=1\n')
        port = Peer(result=OK + b'unrelated\n' + rows)
        sender.transfer(port, PAYLOAD)
        with redirect_stdout(StringIO()) as output:
            sender.watch(port)
        self.assertEqual(output.getvalue().splitlines(), rows.decode().splitlines())
        self.assertEqual(port.written, SEND + PAYLOAD)

    def test_watch_stops_on_guard(self):
        with self.assertRaisesRegex(ValueError, 'power check'):
            sender.watch(Peer(ready=b'OPENFLIP_WEB_POWER_STOP 2 4400100 1\n'))

    def test_wifi_memory_report(self):
        rows = (b'OPENFLIP_MEMORY 142592 146800 253000 0 0\n'
                b'OPENFLIP_MEMORY -1 -1 255111 -1 -1\n'
                b'OPENFLIP_RAM nokia-beatles modules_failed=0 display=1 key_presses=0 switches=0 remaining=1\n')
        with redirect_stdout(StringIO()) as out:
            sender.watch(Peer(ready=b'OPENFLIP_MEMORY private 0 0 0 0\n' + rows), wifi=True)
        self.assertEqual(out.getvalue().splitlines(), rows.decode().splitlines())

    def test_video_report(self):
        end = b'OPENFLIP_RAM nokia-beatles modules_failed=0 display=1 key_presses=0 switches=0 remaining=1\n'
        rows = (b'OPENFLIP_CAMERA 1 0\nOPENFLIP_CAMERA 1 19\n'
                b'OPENFLIP_VIDEO 0 12\nOPENFLIP_VIDEO 126 0\n')
        for wifi in (True, False):
            with redirect_stdout(StringIO()) as out:
                sender.watch(Peer(ready=b'OPENFLIP_CAMERA 1 text\nOPENFLIP_VIDEO private\nOPENFLIP_VIDEO 0 0\n' + rows + end), wifi=wifi)
            self.assertEqual(out.getvalue(), ((rows if wifi else b'') + end).decode())

    def test_wifi_calibrated_voltage_report(self):
        rows = (b'OPENFLIP_BMS 2 1 661 6694 14698 39287 31128 37495 4273893 4277721\n'
                b'OPENFLIP_VADC_LIVE 4273893 39287 31128 37495\n'
                b'OPENFLIP_RAM nokia-beatles modules_failed=0 display=1 key_presses=0 switches=0 remaining=1\n')
        with redirect_stdout(StringIO()) as out:
            sender.watch(Peer(ready=rows), wifi=True)
        self.assertEqual(out.getvalue(), rows.decode('ascii'))

    def test_wifi_report_names_the_tool(self):
        end = (b'OPENFLIP_RAM nokia-beatles modules_failed=0 display=1 key_presses=0 switches=0 remaining=1\n')
        rows = b'OPENFLIP_BROWSER 1 1 20 4936 youtube\nOPENFLIP_BROWSER 0 0 0 -1 -\n'
        odd = b'OPENFLIP_BROWSER 1 1 20 4936 https://example.org\nOPENFLIP_BROWSER 1 1 20 youtube\n'
        for wifi in (False, True):
            with redirect_stdout(StringIO()) as out:
                sender.watch(Peer(ready=odd + rows + end), wifi=wifi)
            self.assertEqual(out.getvalue(), ((rows if wifi else b'') + end).decode())

    def test_wifi_report_says_why_a_page_ended(self):
        end = b'OPENFLIP_RAM nokia-beatles modules_failed=0 display=1 key_presses=0 switches=0 remaining=1\n'
        rows = (b'OPENFLIP_WEB_END watchdog dumped ABRT\nOPENFLIP_WEB_END oom-kill killed KILL\n'
                b'OPENFLIP_WEB_END success exited 0\n')
        odd = b'OPENFLIP_WEB_END success exited\nOPENFLIP_WEB_END https://example.org exited 0\n'
        for wifi in (False, True):
            with redirect_stdout(StringIO()) as out:
                sender.watch(Peer(ready=odd + rows + end), wifi=wifi)
            self.assertEqual(out.getvalue(), ((rows if wifi else b'') + end).decode())

    def test_saved_network_is_sent_once_and_never_printed(self):
        line = saved_wifi.record('Café', 'correct #horse')
        self.assertEqual(line, b'OPENFLIP_JOIN 436166c3a9 ' + b'correct #horse'.hex().encode() + b'\n')
        for name, password in (('', 'x' * 8), ('x' * 33, 'x' * 8), ('x', 'short'), ('x', 'x' * 64), ('x', 'pässword')):
            with self.assertRaises(ValueError):
                saved_wifi.record(name, password)
        end = b'OPENFLIP_RAM nokia-beatles modules_failed=0 display=1 key_presses=0 switches=0 remaining=1\n'
        ask = b'OPENFLIP_WIFI_SAVED\n'
        for saved, answer in ((line, line + b'OPENFLIP_JOIN -\n'), (None, b'OPENFLIP_JOIN -\n' * 2)):
            port = Peer(ready=ask * 2 + line + b'OPENFLIP_WIFI 10 0 0\n' + end)
            with redirect_stdout(StringIO()) as out:
                sender.watch(port, wifi=True, saved=saved)
            self.assertEqual(port.written, answer)
            self.assertEqual(out.getvalue(), 'OPENFLIP_WIFI 10 0 0\n' + end.decode())

    @unittest.skipUnless(sys.platform == 'win32', 'DPAPI')
    def test_saved_network_is_encrypted(self):
        file = self.root / 'private/net'
        with patch.object(saved_wifi, 'FILE', file), patch('builtins.input', return_value='Home'), \
                patch.object(saved_wifi, 'getpass', return_value='password1'):
            saved_wifi.main([])
            self.assertNotIn(b'password1', file.read_bytes())
            self.assertNotIn(b'password1'.hex().encode(), file.read_bytes())
            self.assertEqual(saved_wifi.load(), saved_wifi.record('Home', 'password1'))
            saved_wifi.main(['--forget'])
            with self.assertRaises(ValueError):
                saved_wifi.load()

    def test_pictures_wait_for_the_session(self):
        end = b'OPENFLIP_RAM nokia-beatles modules_failed=0 display=1 key_presses=0 switches=0 remaining=1\n'
        for report, asked in ((b'', b''), (b'OPENFLIP_BROWSER 0 0 0 -1 -\n' + b'x' * 600 + b'\n', b'OPENFLIP_SCREEN 1\n')):
            port = Peer(ready=report + end)
            sender.watch(port, wifi=True, screen=sender.Screen(self.root / 'pictures'))
            self.assertEqual(port.written, asked)
        with self.assertRaises(SystemExit), redirect_stderr(StringIO()):
            sender.main(['--send', '--watch', '--screens', 'x'])

    def test_keys_from_a_file(self):
        folder = self.root / 'pictures'
        screen = sender.Screen(folder)
        sent = []
        port = SimpleNamespace(write=lambda data: sent.append(bytes(data)) or len(data))
        (folder / 'keys').write_text('ddo')
        screen.ask(port, 1e12)
        self.assertFalse(sent)                  # not before the session reports
        screen.take(b'OPENFLIP_BROWSER 0 0 0 -1 -')
        for text, wire in (('ddo_h5\n', b'OPENFLIP_KEYS ddo_h5\n'), ('dpo', None), ('d' * 33, None),
                           ('o\nOPENFLIP_END', None), ('end', b'OPENFLIP_END\n')):
            (folder / 'keys').write_text(text)
            screen.next = sender.time.monotonic() + 9
            sent.clear()
            screen.ask(port, 1e12)
            self.assertEqual(sent, [wire] if wire else [])
            self.assertFalse((folder / 'keys').exists())

        def gone(size):
            raise OSError('device gone')
        sender.watch(SimpleNamespace(write=port.write, read=gone), wifi=True, screen=screen)
        screen.ending = False
        with self.assertRaises(OSError):
            sender.watch(SimpleNamespace(write=port.write, read=gone), wifi=True, screen=screen)

    def test_cached_diagnostic_cannot_override_guard(self):
        sample = b'OPENFLIP_BMS 1 1 9 3200 14798 39390 31127 37495 4303254 4307964\n'
        stop = b'OPENFLIP_WEB_POWER_STOP 2 4439400 1\n'
        port = Peer(ready=b'OPENFLIP_BMS invalid\n' + sample + stop)
        with redirect_stdout(StringIO()) as out, self.assertRaisesRegex(ValueError, 'power check'):
            sender.watch(port, wifi=True)
        self.assertEqual(out.getvalue(), (sample + stop).decode('ascii'))
        self.assertFalse(port.written)

    def test_invalid_local_files_never_open_usb(self):
        for data in [PAYLOAD[:-1], b'bad!' + PAYLOAD[4:], PAYLOAD[:-1] + b'?', b'']:
            self.file.write_bytes(data)
            with self.assertRaises(ValueError):
                sender.main(['--send'])
        self.file.write_bytes(PAYLOAD)
        for name in ['other.squashfs', 'usr.squashfs\nextra']:
            self.checksum.write_text(f'{DIGEST}  {name}\n', 'ascii')
            with self.assertRaises(ValueError):
                sender.main(['--send'])
        with self.assertRaises(ValueError):
            sender.check_size((120 << 20) + 4096)
        self.send.assert_not_called()

    def test_exactly_one_gadget(self):
        other = SimpleNamespace(device='COM8', vid=0x18d1, pid=0xd00d)
        gadget = SimpleNamespace(device='COM13', vid=0x1d6b, pid=0x0104)
        self.assertIsNone(sender.select_port([other]))
        self.assertEqual(sender.select_port([other, gadget]), 'COM13')
        with self.assertRaises(ValueError):
            sender.select_port([gadget, gadget])
        gadget.device = 'COM3\n'
        with self.assertRaises(ValueError):
            sender.select_port([gadget])

    def test_windows_port_appears_before_path(self):
        device = SimpleNamespace(device='COM3', vid=0x1d6b, pid=0x0104)
        discover = Mock(return_value=[device])
        peer = Peer()
        missing = OSError("could not open port 'COM3': FileNotFoundError(2, 'missing', None, 2)")
        connect = Mock(side_effect=[missing, peer])
        with patch.object(sender.time, 'sleep') as sleep:
            self.assertIs(sender.open_port(discover, connect, 5), peer)
            sleep.assert_called_once_with(0.25)
        self.assertEqual(discover.call_count, 2)
        self.assertFalse(peer.written)
        with self.assertRaises(PermissionError):
            sender.open_port(discover, Mock(side_effect=PermissionError()), 5)
        with patch.object(sender.time, 'sleep'), patch.object(sender.time, 'monotonic', side_effect=[0, 1, 5]):
            with self.assertRaises(TimeoutError):
                sender.open_port(discover, Mock(side_effect=missing), 5)

    def test_short_writes_repeat_and_following_telemetry(self):
        port = Peer(grant=READY + GO, result=OK + b'OPENFLIP_UI ', limit=37)
        sender.transfer(port, PAYLOAD)
        self.assertEqual(port.written, SEND + PAYLOAD)
        self.assertEqual(port.queue, b'OPENFLIP_UI ')

    def test_wrong_ready_sends_nothing(self):
        for line in [READY.replace(DIGEST.encode(), b'0' * 64),
                     READY.replace(b'131072', b'131073'), READY.replace(b'\r', b''),
                     b'unknown' * 24 + b'\n', GO, OK]:
            port = Peer(ready=line)
            with self.assertRaises(ValueError):
                sender.transfer(port, PAYLOAD)
            self.assertFalse(port.written)

    def test_no_data_without_grant_or_on_premature_ack(self):
        for grant in [OK, b'OPENFLIP_WEB_GO\n', GO + OK, READY + b'NO\n']:
            port = Peer(grant=grant)
            with self.assertRaises(ValueError):
                sender.transfer(port, PAYLOAD)
            self.assertEqual(port.written, SEND)

    def test_requires_final_mount_ack(self):
        for line in [GO, b'OPENFLIP_WEB_FAIL\r\n', b'OPENFLIP_WEB_OK\n']:
            port = Peer(result=line)
            with self.assertRaises(ValueError):
                sender.transfer(port, PAYLOAD)
            self.assertEqual(port.written, SEND + PAYLOAD)

    def test_timeout_and_stalled_write(self):
        with patch.object(sender.time, 'monotonic', side_effect=[0, 0, 31]):
            with self.assertRaises(TimeoutError):
                sender.transfer(Peer(ready=b''), PAYLOAD)
        with self.assertRaises(OSError):
            sender.transfer(Peer(limit=0), PAYLOAD)

    def test_timeout_even_after_last_byte_sent(self):
        port = Peer(result=b'')
        def elapsed():
            return 151 if len(port.written) == len(SEND) + len(PAYLOAD) else 0
        with patch.object(sender.time, 'monotonic', side_effect=elapsed):
            with self.assertRaises(TimeoutError):
                sender.transfer(port, PAYLOAD)
        self.assertEqual(port.written, SEND + PAYLOAD)

    def test_power_diagnostic_before_grant_and_during_stalled_write(self):
        class StalledPeer(Peer):
            def write(self, data):
                if self.written == SEND:
                    self.queue.extend(POWER)
                    raise OSError('Device stopped accepting data')
                return super().write(data)
        for port in [Peer(grant=POWER), StalledPeer()]:
            with self.assertRaisesRegex(ValueError, '4482000 uV'):
                sender.transfer(port, PAYLOAD)
            self.assertEqual(port.written, SEND)

    def test_power_abort_during_upload(self):
        class AbortingPeer(Peer):
            def write(self, data):
                count = super().write(data)
                if len(self.written) > len(SEND):
                    self.queue.extend(POWER)
                return count
        port = AbortingPeer()
        with self.assertRaisesRegex(ValueError, '4482000 uV'):
            sender.transfer(port, PAYLOAD)
        self.assertEqual(port.written, SEND + PAYLOAD[:65536])


if __name__ == '__main__':
    unittest.main()
