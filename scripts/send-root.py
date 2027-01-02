"""Send a test system to a phone that was started with openflip.ram.

Run on Windows after the handset test image was started in RAM. It sends
root.squashfs into the phone's memory and nothing else. The phone checks the
size and SHA-256 from its own command line and never writes to its storage.
With no --send this only checks the file. See docs/boot.md.

--report FILE then asks the phone's test shell how it is, shows what the phone
says until it leaves the cable, and keeps it all in FILE. Without --send it
connects to a test that is already running, such as after the cable was out.
Read FILE before you share it.
"""
import argparse
from hashlib import sha256
from pathlib import Path
import re
import runpy
import sys
import time

WEB = runpy.run_path(str(Path(__file__).with_name('send-web-runtime.py')))
MAX_BYTES = WEB['MAX_BYTES']
LIMIT = 600    # seconds, as in the phone's test-guard.sh
# What the phone is asked. Nothing here changes it or names a network.
STATE = (
    'cat /proc/uptime', 'systemctl is-system-running', 'systemctl --failed --no-legend --plain',
    'systemctl is-active openflip-health.target openflip.service openflip-device.service openflip-phone.service',
    'openflip-device status', "grep -E 'MemTotal|MemAvailable|Swap' /proc/meminfo; cat /proc/loadavg",
    "dmesg | grep -iE 'error|fail|timeout|reset|deferred' | grep -v OPENFLIP | tail -40",
)
FIRST = (
    'uname -r; grep VERSION= /etc/os-release', *STATE, 'systemctl show -p KernelTimestampMonotonic -p UserspaceTimestampMonotonic -p FinishTimestampMonotonic',
    "grep -E '^N|^H' /proc/bus/input/devices", 'ls /sys/class/leds /sys/class/backlight /sys/class/power_supply /sys/class/net /sys/class/sound',
    'head -n1 /sys/class/leds/*/brightness /sys/class/backlight/*/brightness',
    'cd /sys/devices/system/cpu/cpu0/cpufreq && grep . scaling_governor scaling_available_frequencies scaling_cur_freq; cd /',
    'cat /sys/devices/system/cpu/cpu0/cpuidle/state*/name /sys/power/mem_sleep',
    'openflip-media --self-test',
)
LAST = (*STATE, 'journalctl -b -u openflip-device --no-pager -o short-monotonic | tail -80', 'journalctl -b -p warning --no-pager -o short-monotonic | grep -v OPENFLIP_GUARD | tail -60')


def load_root(path):
    """Read once, so the bytes checked here are the bytes sent."""
    size = path.stat().st_size
    WEB['check_size'](size)
    payload = path.read_bytes()
    if len(payload) != size or not payload.startswith(b'hsqs'):
        raise ValueError(f'{path.name} is not a complete SquashFS')
    return payload


def command_line(payload):
    """The word that the boot image needs for exactly this system."""
    return f'openflip.ram={sha256(payload).hexdigest()},{len(payload)}'


class Progress:
    """The serial port, counting what was sent."""

    def __init__(self, port, total, report=print):
        self.port, self.total, self.report = port, total, report
        self.sent = self.shown = 0

    def read(self, size):
        return self.port.read(size)

    @property
    def in_waiting(self):
        return self.port.in_waiting

    def write(self, data):
        count = self.port.write(data)
        self.sent += count or 0
        tenth = min(self.sent * 10 // self.total, 10)
        if tenth > self.shown:
            self.shown = tenth
            self.report(f'{tenth * 10}%')
        return count


class Report:
    """The root shell on the cable. Everything it says goes into a file, and to the screen."""

    def __init__(self, port, path, show=print):
        self.port, self.path, self.show, self.line = port, path, show, b''

    def read(self):
        """What came since the last time. OSError when the phone is gone."""
        data = self.port.read(4096)
        with self.path.open('ab') as file:
            file.write(data)
        *lines, self.line = (self.line + data).split(b'\n')
        for line in lines:
            self.show(re.sub(rb'\x1b\[[0-9;?]*[a-zA-Z]|[^\x20-\x7e\t]', b'', line).decode())
        return data

    def until(self, pattern, seconds):
        text, end = b'', time.monotonic() + seconds
        while not (found := re.search(pattern, text, re.M)) and time.monotonic() < end:
            text += self.read()
        return text[:found.start()].decode(errors='replace') if found else None

    def ask(self, command, seconds=25):
        """What the command printed, or None without an end. The echo of the line has quotes in the mark."""
        self.port.write(f'{command}; echo "END"$?\n'.encode())
        return self.until(rb'^END\d+\r?$', seconds)

    def follow(self, end=LIMIT, settle=30):
        """Two rounds of questions, and everything between. Returns the answers."""
        self.port.write(b'\n')
        if self.until(rb'openflip# ', 120) is None:
            raise ValueError('No shell on the cable. The transfer was good, so look at the phone')
        answers, begun = {}, time.monotonic()
        up = re.search(r'^(\d+)\.\d+ \d', self.ask('cat /proc/uptime') or '', re.M)
        last = begun + max(end - (int(up[1]) if up else 60) - 60, 0)
        self.until(b'(?!)', min(settle, max(last - time.monotonic(), 0)))
        try:
            for command in FIRST:
                answers[command] = self.ask(command)
            self.show('\n*** The first report is done. Now look at the phone and press its keys. ***\n')
            self.until(b'(?!)', last - time.monotonic())
            for command in LAST:
                answers[command] = self.ask(command)
            self.until(b'(?!)', 120)
        except OSError:
            self.show(f'The phone left the cable. Report in {self.path}')
        return answers


def connect(wait):
    if sys.platform != 'win32':
        raise ValueError('The phone is reached from Windows only')
    sys.path.insert(0, str(WEB['OUT'] / 'native-edl/.python'))
    import serial
    from serial.tools import list_ports

    return WEB['open_port'](list_ports.comports, serial.Serial, wait)


def send(payload, wait, report=None):
    # Never into a second start: a transfer that broke off needs a new boot.
    with connect(wait) as port:
        start = time.monotonic()
        WEB['transfer'](Progress(port, len(payload), lambda text: print(text, flush=True)), payload)
        print(f'OPENFLIP_ROOT_MOUNTED after {time.monotonic() - start:.0f} s, test console on {port.port}', flush=True)
        if report:
            Report(port, report).follow()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument('root', type=Path, help='root.squashfs, padded to 4096 bytes')
    parser.add_argument('--send', action='store_true', help='send it to the waiting phone')
    parser.add_argument('--wait', type=int, default=60, help='seconds to wait for the phone on USB (1-180)')
    parser.add_argument('--report', type=Path, help='new file for what the phone says about itself')
    args = parser.parse_args(argv)
    if not 1 <= args.wait <= 180:
        parser.error('--wait must be between 1 and 180 seconds')
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.touch(exist_ok=False)
    payload = load_root(args.root)
    print(f'OPENFLIP_ROOT_CHECKED {command_line(payload)}', flush=True)
    if args.send:
        send(payload, args.wait, args.report)
    elif args.report:
        with connect(args.wait) as port:
            Report(port, args.report).follow(settle=2)


if __name__ == '__main__':
    try:
        main()
    except (ImportError, OSError, ValueError) as exc:
        sys.exit(f'Transfer stopped. {exc}')
