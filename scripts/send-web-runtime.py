"""Check OpenFlip's staged /usr or send it to a waiting RAM-only web trial.

Run on Windows after boot-ram.py starts the web image. Leave watch-phone.ps1
closed until the transfer ends. With no --send this is entirely offline.
"""
import argparse
import base64
from hashlib import sha256
from pathlib import Path
import re
import stat
import struct
import sys
import time
import zlib

OUT = Path(__file__).resolve().parents[1] / 'out'
BUILD = OUT / 'nokia-beatles/web'
MAX_BYTES = 120 << 20
CHUNK = 65536


def check_size(size):
    if not 4096 <= size <= MAX_BYTES or size % 4096:
        raise ValueError('Unexpected runtime size or padding')


def load_runtime(directory):
    # Read once so the exact bytes checked here are the bytes we transmit.
    path = directory / 'usr.squashfs'
    manifest = directory / 'usr.squashfs.sha256'
    info = path.lstat()
    meta = manifest.lstat()
    if not stat.S_ISREG(info.st_mode) or not stat.S_ISREG(meta.st_mode) or meta.st_size > 100:
        raise ValueError('Expected a regular SquashFS and checksum file')
    check_size(info.st_size)
    with path.open('rb') as source:
        payload = source.read(info.st_size + 1)
    if len(payload) != info.st_size or not payload.startswith(b'hsqs'):
        raise ValueError('Invalid or truncated SquashFS')
    expected = sha256(payload).hexdigest() + '  usr.squashfs\n'
    if manifest.read_text('ascii') != expected:
        raise ValueError('Wrong usr.squashfs checksum or filename')
    return payload


def select_port(ports):
    # This is a shared Linux gadget ID. The READY check binds the session
    # to the specific runtime requested by the OpenFlip RAM image.
    candidates = [p.device for p in ports if (p.vid, p.pid) == (0x1d6b, 0x0104)]
    if not candidates:
        return None
    if len(candidates) != 1 or not re.fullmatch(r'COM[1-9][0-9]{0,3}', candidates[0] or ''):
        raise ValueError('Need exactly one Linux test ACM device with a usable COM port')
    return candidates[0]


def check_time(deadline):
    if time.monotonic() >= deadline:
        raise TimeoutError('Timed out waiting for the RAM runtime transfer')


def response(port, deadline):
    # Keep later frames (including normal handset telemetry after OK) unread.
    line = bytearray()
    while len(line) < 160:
        check_time(deadline)
        byte = port.read(1)
        line.extend(byte)
        if byte == b'\n':
            if re.fullmatch(rb'OPENFLIP_POWER -?[0-9]{1,10}(?: -?[0-9]{1,10}){9}\r?\n', line):
                uv = int(line.split()[4])
                voltage = 'unavailable' if uv == -2147483648 else f'{uv} uV'
                raise ValueError(f'Handset stopped the transfer on a power check (voltage {voltage})')
            if line == b'OPENFLIP_WEB_FAIL\r\n':
                raise ValueError('Handset rejected the RAM runtime')
            return bytes(line)
    raise ValueError('Oversized USB status line')


def write_all(port, data, deadline, *, upload=False):
    remaining = memoryview(data)
    while remaining:
        check_time(deadline)
        if upload and port.in_waiting:
            response(port, deadline)  # surface a device power warning
            raise ValueError('Unexpected status during the USB transfer')
        part = remaining[:CHUNK]
        try:
            count = port.write(part)
        except OSError:
            # An abort may have left the final diagnostic queued while the
            # host was blocked writing to a receiver that had stopped.
            if upload and port.in_waiting:
                response(port, deadline)
            raise
        if not count or not 0 < count <= len(part):
            raise OSError('Invalid or stalled USB write')
        remaining = remaining[count:]


def transfer(port, payload, wait=30):
    identity = f'{len(payload)} {sha256(payload).hexdigest()}'.encode('ascii')
    ready = b'OPENFLIP_WEB_READY ' + identity + b'\r\n'
    deadline = time.monotonic() + wait
    if response(port, deadline) != ready:
        raise ValueError('The RAM image did not request this exact runtime')
    write_all(port, b'OPENFLIP_WEB_SEND ' + identity + b'\n', deadline)
    line = response(port, deadline)
    # A repeat announcement may already have been in flight before SEND.
    while line == ready:
        line = response(port, deadline)
    if line != b'OPENFLIP_WEB_GO\r\n':
        raise ValueError('Missing runtime transfer grant')
    deadline = time.monotonic() + 150
    write_all(port, payload, deadline, upload=True)
    if response(port, deadline) != b'OPENFLIP_WEB_OK\r\n':
        raise ValueError('No verified RAM mount acknowledgement')


class Screen:
    """Asks the phone for its picture every few seconds and keeps those that differ.

    A file named "keys" in the same folder is sent and removed. Its text is what
    native/probe/remote-keys.h explains, or "end" to end the session.
    """
    WIDTH, HEIGHT, EVERY = 240, 320, 3
    STATES = ('lit', 'dark', 'cover', 'closed')

    def __init__(self, folder):
        self.folder = Path(folder)
        self.folder.mkdir(parents=True, exist_ok=True)
        self.rows = [bytes(self.WIDTH * 2)] * self.HEIGHT
        self.whole = True       # nothing received yet, or not correctly
        self.next = None        # no session yet: Wi-Fi setup reads this port itself
        self.state = None
        self.ending = False

    def ask(self, port, deadline):
        if self.next is None:
            return
        keys = self.folder / 'keys'
        if keys.exists():
            text = keys.read_text('ascii').strip()
            keys.unlink()
            if text == 'end':
                self.ending = True
                write_all(port, b'OPENFLIP_END\n', deadline)
            elif re.fullmatch(r'(?:[udlrob<>e+_COh0-9*#-]){1,32}', text):
                write_all(port, f'OPENFLIP_KEYS {text}\n'.encode('ascii'), deadline)
            else:
                text = 'refused'
            print('OPENFLIP_KEYS', text, flush=True)
        if time.monotonic() < self.next:
            return
        write_all(port, b'OPENFLIP_SCREEN 1\n' if self.whole else b'OPENFLIP_SCREEN 0\n', deadline)
        self.whole = True       # until the sum of the answer is right
        self.next = time.monotonic() + self.EVERY

    def take(self, row):
        """True if this line belongs to a picture."""
        if row.startswith(b'OPENFLIP_BROWSER ') and self.next is None:
            self.next = time.monotonic()
        part = re.fullmatch(rb'OPENFLIP_ROW ([0-9]{1,3}) ([A-Za-z0-9+/]{640})', row)
        if part and int(part[1]) < self.HEIGHT:
            self.rows[int(part[1])] = base64.b64decode(part[2])
            return True
        end = re.fullmatch(rb'OPENFLIP_SCREEN ([0-3]) ([0-9]{1,3}) ([0-9]{1,10})', row)
        if not end:
            return row.startswith(b'OPENFLIP_ROW ')
        if zlib.adler32(b''.join(self.rows)) != int(end[3]):
            return True
        self.whole = False
        state = self.STATES[int(end[1])]
        if int(end[2]) or state != self.state:
            self.state = state
            path = self.folder / f'{time.strftime("%H%M%S")}-{state}.png'
            path.write_bytes(self.png())
            print('OPENFLIP_SCREEN', state, path.name, flush=True)
        return True

    def png(self):
        def chunk(kind, data):
            return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))

        body = bytearray()
        for row in self.rows:
            body.append(0)
            for value, in struct.iter_unpack('<H', row):
                red, green, blue = value >> 11, value >> 5 & 63, value & 31
                body += bytes((red << 3 | red >> 2, green << 2 | green >> 4, blue << 3 | blue >> 2))
        header = struct.pack('>IIBBBBB', self.WIDTH, self.HEIGHT, 8, 2, 0, 0, 0)
        return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header) + chunk(b'IDAT', zlib.compress(bytes(body))) +
                chunk(b'IEND', b''))


def watch(port, wifi=False, screen=None, saved=None):
    """Watch the acknowledged port. The phone gets the PC time, and requests for its picture.

    saved is the join record of the owner's test network. It is never printed.
    """
    deadline = time.monotonic() + (3925 if wifi else 85)
    clock_sent = False
    pending = bytearray()
    while time.monotonic() < deadline:
        if screen:
            screen.ask(port, deadline)
        try:
            pending.extend(port.read(512))
        except OSError:
            if screen and screen.ending:    # the phone went off, as asked
                print('OPENFLIP_ENDED', flush=True)
                return
            raise
        while b'\n' in pending:
            row, _, pending = pending.partition(b'\n')
            row = bytes(row).rstrip(b'\r')
            if screen and screen.take(row):
                continue
            if wifi and row == b'OPENFLIP_WIFI_CLOCK' and not clock_sent:
                write_all(port, f'OPENFLIP_UTC {int(time.time())}\n'.encode('ascii'), deadline)
                clock_sent = True
            elif wifi and row == b'OPENFLIP_WIFI_SAVED':
                write_all(port, saved or b'OPENFLIP_JOIN -\n', deadline)
                saved = None
            elif wifi and re.fullmatch(rb'OPENFLIP_CAMERA 1 [0-9]{1,4}', row):
                print(row.decode('ascii'), flush=True)
            elif wifi and re.fullmatch(rb'OPENFLIP_VIDEO (?:0 12|[1-9][0-9]{0,2} 0)', row):
                print(row.decode('ascii'), flush=True)
            elif wifi and re.fullmatch(rb'OPENFLIP_(?:BMS(?: [0-9]{1,10}){10}|VADC_LIVE [0-9]{7}(?: [0-9]{5}){3}|MEMORY(?: (?:-1|[0-9]{1,19})){5})', row):
                print(row.decode('ascii'), flush=True)
            elif re.fullmatch(rb'OPENFLIP_(?:UI|POWER|WIKI|BROWSER|WIFI|VADC|WEB_POWER_STOP)(?: -?[0-9]{1,10}){3,10}', row):
                print(row.decode('ascii'), flush=True)
                if row.startswith(b'OPENFLIP_WEB_POWER_STOP '):
                    raise ValueError('Handset stopped the web trial on a power check')
                if row.startswith(b'OPENFLIP_WIFI 5 ') and row != b'OPENFLIP_WIFI 5 0 0':
                    raise ValueError('Handset stopped the Wi-Fi trial during startup')
            elif wifi and re.fullmatch(rb'OPENFLIP_WEB_END(?: [A-Za-z0-9-]{1,16}){3}', row):
                print(row.decode('ascii'), flush=True)
            elif wifi and re.fullmatch(rb'OPENFLIP_BROWSER(?: -?[0-9]{1,10}){4} (?:-|[a-z]{1,16})', row):
                print(row.decode('ascii'), flush=True)
            elif re.fullmatch(rb'OPENFLIP_RAM nokia-beatles modules_failed=0 display=1 '
                              rb'key_presses=\d+ switches=\d+ remaining=\d+', row):
                print(row.decode('ascii'), flush=True)
                if row.endswith(b' remaining=1'):
                    return
        if len(pending) > 1024:
            raise ValueError('Oversized USB telemetry line')
    raise TimeoutError('No final countdown from the web trial')


def open_port(discover, connect, wait):
    deadline = time.monotonic() + wait
    while True:
        name = select_port(discover())
        check_time(deadline)
        if name:
            try:
                return connect(name, 115200, timeout=0.1, write_timeout=3)
            except OSError as error:
                # Windows can list the ACM device before the COM path exists.
                # pyserial on Windows embeds repr(WinError()) in SerialException.
                if not isinstance(error, FileNotFoundError) and not str(error).startswith(
                        f"could not open port {name!r}: FileNotFoundError(2,"):
                    raise
        time.sleep(0.25)


def send(payload, wait, monitor=False, *, wifi=False, screens=None, saved=None):
    if sys.platform != 'win32':
        raise ValueError('--send requires Windows')
    sys.path.insert(0, str(OUT / 'native-edl/.python'))
    import serial
    from serial.tools import list_ports

    # Never retry a transfer, a disconnect or a power stop.
    with open_port(list_ports.comports, serial.Serial, wait) as port:
        transfer(port, payload)
        print('OPENFLIP_WEB_RUNTIME_MOUNTED', flush=True)
        if monitor:
            watch(port, wifi, Screen(screens) if screens else None, saved)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument('--send', action='store_true', help='send to the waiting OpenFlip RAM trial')
    parser.add_argument('--watch', action='store_true', help='with --send, follow the Wikipedia and voltage records')
    parser.add_argument('--wifi', action='store_true', help='use the isolated WLAN build')
    parser.add_argument('--screens', metavar='FOLDER',
                        help='with --wifi --watch, keep pictures of the screen and press keys. They can show private things.')
    parser.add_argument('--saved-wifi', action='store_true',
                        help='with --wifi --watch, join the network that saved_wifi.py keeps for this Windows user')
    parser.add_argument('--wait', type=int, default=60, help='seconds to wait for USB discovery (1-300)')
    args = parser.parse_args(argv)
    if args.watch and not args.send:
        parser.error('--watch requires --send')
    if args.wifi and args.send and not args.watch:
        parser.error('Wi-Fi startup requires --send --watch to set the time for HTTPS')
    if args.screens and not (args.wifi and args.watch):
        parser.error('--screens requires --wifi --send --watch')
    if args.saved_wifi and not (args.wifi and args.watch):
        parser.error('--saved-wifi requires --wifi --send --watch')
    if not 1 <= args.wait <= 300:
        parser.error('--wait must be between 1 and 300 seconds')
    payload = load_runtime(BUILD.with_name('wifi') if args.wifi else BUILD)
    print(f'OPENFLIP_WEB_RUNTIME_CHECKED {len(payload)} {sha256(payload).hexdigest()}', flush=True)
    if args.send:
        saved = None
        if args.saved_wifi:
            sys.path.insert(0, str(Path(__file__).resolve().parent))
            import saved_wifi
            saved = saved_wifi.load()
        send(payload, args.wait, args.watch, wifi=args.wifi, screens=args.screens, saved=saved)


if __name__ == '__main__':
    try:
        main()
    except (ImportError, OSError, ValueError) as exc:
        sys.exit(f'Web runtime transfer stopped. {exc}')
