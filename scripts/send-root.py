"""Send a test system to a phone that was started with openflip.ram.

Run on Windows after the handset test image was started in RAM. It sends
root.squashfs into the phone's memory and nothing else. The phone checks the
size and SHA-256 from its own command line and never writes to its storage.
With no --send this only checks the file. See docs/boot.md.
"""
import argparse
from hashlib import sha256
from pathlib import Path
import runpy
import sys
import time

WEB = runpy.run_path(str(Path(__file__).with_name('send-web-runtime.py')))
MAX_BYTES = WEB['MAX_BYTES']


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


def send(payload, wait):
    if sys.platform != 'win32':
        raise ValueError('--send requires Windows')
    sys.path.insert(0, str(WEB['OUT'] / 'native-edl/.python'))
    import serial
    from serial.tools import list_ports

    # Never into a second start: a transfer that broke off needs a new boot.
    with WEB['open_port'](list_ports.comports, serial.Serial, wait) as port:
        start = time.monotonic()
        WEB['transfer'](Progress(port, len(payload), lambda text: print(text, flush=True)), payload)
        print(f'OPENFLIP_ROOT_MOUNTED after {time.monotonic() - start:.0f} s, test console on {port.port}', flush=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument('root', type=Path, help='root.squashfs, padded to 4096 bytes')
    parser.add_argument('--send', action='store_true', help='send it to the waiting phone')
    parser.add_argument('--wait', type=int, default=60, help='seconds to wait for the phone on USB (1-180)')
    args = parser.parse_args(argv)
    if not 1 <= args.wait <= 180:
        parser.error('--wait must be between 1 and 180 seconds')
    payload = load_root(args.root)
    print(f'OPENFLIP_ROOT_CHECKED {command_line(payload)}', flush=True)
    if args.send:
        send(payload, args.wait)


if __name__ == '__main__':
    try:
        main()
    except (ImportError, OSError, ValueError) as exc:
        sys.exit(f'Transfer stopped. {exc}')
