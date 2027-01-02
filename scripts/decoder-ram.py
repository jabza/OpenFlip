"""Start the video decoder's RAM test on the TA-1168 and keep its report.

usage: decoder-ram.py DIRECTORY [--boot]

DIRECTORY holds the image from decoder-image.py and its SHA256SUMS. Without
--boot this only checks the image. With it, the image goes into the memory of a
phone that waits in the loader, and the report is shown and saved next to the
image. Nothing is flashed. The phone reads one file from its system partition
and switches itself off after about a minute. See docs/video-decoder.md.
"""
import argparse
from hashlib import sha256
from pathlib import Path
import re
import runpy
import struct
import sys
import time

from ram_fastboot import BOOT_SIZE, BRANDED, INSTALLED, OUT, require, run_loader

IMAGE = 'OpenFlip-nokia-beatles-decoder.img'
COMMAND_LINE = b'quiet splash rdinit=/init ro loglevel=3 vt.global_cursor_default=0 panic=10'
SCRIPTS = Path(__file__).resolve().parent
LINE = re.compile(rb'OPENFLIP_DECODER ([ -~]{1,600})')
QUIET, TOTAL = 45, 260


def load(directory):
    data = (directory / IMAGE).read_bytes()
    require(f'{sha256(data).hexdigest()}  {IMAGE}' in (directory / 'SHA256SUMS').read_text().splitlines(),
            'Image checksum mismatch')
    require(4096 < len(data) <= BOOT_SIZE and data.startswith(b'ANDROID!'), 'Not a boot image')
    kernel, _, ramdisk = struct.unpack_from('<3I', data, 8)
    require(data[48:64].rstrip(b'\0') == b'nokia-beatles' and data[64:576].rstrip(b'\0') == COMMAND_LINE,
            'Wrong board or command line')
    at = 2048 + kernel + -kernel % 2048
    boot = runpy.run_path(str(SCRIPTS / 'boot-ram.py'))
    raw = boot['inflate'](data[at:at + ramdisk], 32 << 20)
    require(b'OPENFLIP_DECODER ' in raw and b'nokia,beatles' in raw and b'/modules/order' in raw, 'Not the decoder test')
    return data


def follow(port, show, now=time.monotonic):
    """All lines once. The phone repeats the report at its end for a late reader."""
    lines, pending, told = [], bytearray(), False
    start = heard = now()
    while now() - start < TOTAL and now() - heard < QUIET:
        try:
            data = port.read(512)
        except OSError:
            break
        if not data:
            continue
        heard = now()
        pending += data
        while b'\n' in pending:
            row, _, pending = pending.partition(b'\n')
            match = LINE.fullmatch(row.strip(b'\r\0 '))
            text = match and match[1].decode('ascii')
            if text and not told:
                port.write(b'GO\n')    # the test starts once somebody reads along
                told = True
            if text == 'off':
                return lines, True
            if text and text not in lines:
                lines.append(text)
                show(text)
        del pending[:-2048]
    return lines, False


def verdict(lines, complete):
    words = [line.partition(' ')[2] for line in lines]
    if 'pass' in words:
        return 'PASS. The decoder works.'
    failed = next((word for word in words if word.startswith('fail')), None)
    if failed:
        return f'FAIL: {failed[5:]}'
    steps = [word for word in words if word.startswith(('step', 'ok', 'codecs', 'pictures'))]
    return ('FAIL: no result' if complete else 'FAIL: the phone went silent') + f' after "{(steps or words or ["nothing"])[-1]}"'


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
                                     allow_abbrev=False)
    parser.add_argument('directory', type=Path)
    parser.add_argument('--boot', action='store_true', help='start it on the phone in the loader')
    args = parser.parse_args(argv)
    data = load(args.directory)
    print(f'OPENFLIP_DECODER_PREFLIGHT_OK {len(data):,} bytes, SHA256 {sha256(data).hexdigest()}', flush=True)
    if not args.boot:
        return 0
    sys.path.insert(0, str(OUT / 'native-edl/.python'))
    import serial
    from serial.tools import list_ports

    web = runpy.run_path(str(SCRIPTS / 'send-web-runtime.py'))
    run_loader(data, versions=(INSTALLED, BRANDED))
    print('Started in RAM. Leave the cable in and the flip open.', flush=True)
    with web['open_port'](list_ports.comports, serial.Serial, 60) as port:
        lines, complete = follow(port, lambda text: print(text, flush=True))
    report = args.directory / time.strftime('decoder-%Y%m%d-%H%M%S.txt')
    result = verdict(lines, complete)
    report.write_text('\n'.join([*lines, result]) + '\n', encoding='ascii')
    print(f'{result}\nSaved {report}')
    return 0 if result.startswith('PASS') else 1


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (ImportError, OSError, ValueError, RuntimeError) as exc:
        sys.exit(f'Decoder test stopped. {exc}')
