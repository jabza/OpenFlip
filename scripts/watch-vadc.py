"""Listen for one temporary TA-1168 VADC diagnostic. No serial commands are sent.

Only completed sample logs go to stdout. Comparison details and warnings go to
stderr. Successful reception is not a battery or charger safety determination.
"""
import argparse
from pathlib import Path
import re
import runpy
import sys
import time

SCRIPTS = Path(__file__).resolve().parent
compare = runpy.run_path(str(SCRIPTS / 'compare-battery.py'))
MAX_SAMPLES = 12


def select_port(ports):
    matches = [p.device for p in ports if (p.vid, p.pid) == (0x1d6b, 0x0104)]
    if not matches:
        return None
    if len(matches) != 1 or not re.fullmatch(r'COM[1-9][0-9]{0,3}', matches[0] or ''):
        raise ValueError('Expected exactly one Linux test ACM device on a Windows COM port')
    return matches[0]


def check_time(deadline, now):
    if now() >= deadline:
        raise TimeoutError('Timed out before a complete VADC result')


def check_sample(line):
    match = re.fullmatch(rb'OPENFLIP_VADC ([0-9]{7}) ([0-9]{5}) ([0-9]{5}) ([0-9]{5})', line)
    if not match:
        raise ValueError('Missing or malformed VADC sample')
    uv, *samples = map(int, match.groups())
    if not 3400000 <= uv <= 4400000:
        raise ValueError(f'VM-BMS outside design bounds ({uv} uV)')
    direct, estimate = compare['paired'](uv, *samples)
    for label, value in [('VADC', direct), ('BMS with references', estimate)]:
        if not 3400000 <= value <= 4400000:
            raise ValueError(f'{label} outside design bounds ({value} uV)')
    return line.decode('ascii')


def capture(port, deadline, now=time.monotonic):
    rows = []
    pending = bytearray()
    first = True
    begun = False
    while True:
        check_time(deadline, now)
        byte = port.read(1)
        check_time(deadline, now)
        if not byte:  # Per-read timeout. Keep partial records up to the overall deadline.
            continue
        if byte != b'\n':
            if len(pending) >= 96:
                raise ValueError('Oversized VADC record')
            pending.extend(byte)
            continue
        line = bytes(pending).removesuffix(b'\r').removesuffix(b'\r')
        pending.clear()
        # Windows may open in the middle of a line. A complete BEGIN is optional.
        if first and not line.startswith(b'OPENFLIP'):
            first = False
            continue
        first = False
        if line == b'OPENFLIP_VADC_BEGIN' and not rows and not begun:
            begun = True
            continue
        stop = re.fullmatch(rb'OPENFLIP_VADC_STOP ([1-9][0-9]{0,2})', line)
        if stop:
            raise ValueError(f'Handset stopped the VADC diagnostic (code {int(stop[1])})')
        if line == b'OPENFLIP_VADC_DONE':
            if not rows:
                raise ValueError('No VADC samples received')
            return rows
        if len(rows) >= MAX_SAMPLES:
            raise ValueError('Too many VADC samples')
        row = check_sample(line)
        print(compare['report'](row), file=sys.stderr, flush=True)
        rows.append(row)


def listen(ports, open_port, wait, now=time.monotonic, sleep=time.sleep):
    if not 1 <= wait <= 300:
        raise ValueError('Expected a timeout of 1 to 300 seconds')
    deadline = now() + wait
    while True:
        check_time(deadline, now)
        name = select_port(ports())
        check_time(deadline, now)
        if name:
            with open_port(name, 115200, timeout=0.1) as port:
                return capture(port, deadline, now)
        sleep(0.2)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument('--listen', required=True, action='store_true', help='listen on the Windows ACM port')
    parser.add_argument('--wait', type=int, default=90, help='total seconds for discovery and capture (1-300)')
    args = parser.parse_args(argv)
    if sys.platform != 'win32':
        parser.error('The serial listener requires Windows')
    sys.path.insert(0, str(SCRIPTS.parent / 'out/native-edl/.python'))
    import serial
    from serial.tools import list_ports

    rows = listen(list_ports.comports, serial.Serial, args.wait)
    print(*rows, sep='\n', flush=True)
    print(f'OPENFLIP_VADC_DONE samples={len(rows)}', file=sys.stderr)


if __name__ == '__main__':
    try:
        main()
    except (ImportError, OSError, ValueError) as exc:
        sys.exit(f'VADC capture stopped. {exc}')
