"""Try the normal loader, or its watchdog test, in RAM on the TA-1168.

usage: boot-normal-ram.py DIRECTORY [--boot]

DIRECTORY holds one image from phone-normal-loader.sh and its SHA256SUMS.
Without --boot nothing opens USB. The installed loader is never replaced, and
neither image writes to a phone that has no OpenFlip records in cache.

OpenFlip-lk2nd-normal.img shows the start screen, finds no OpenFlip and waits
in Fastboot under its own name. OpenFlip-lk2nd-watchdog.img hangs on purpose.
The power chip has to restart the phone after about a minute, without a key.
"""
import argparse
from hashlib import sha256
from pathlib import Path
import runpy
import time

from ram_fastboot import BRANDED, INSTALLED, NORMAL, LoaderNotReady, require, run_loader

IMAGES = {'OpenFlip-lk2nd-normal.img': NORMAL, 'OpenFlip-lk2nd-watchdog.img': INSTALLED}
check_image = runpy.run_path(str(Path(__file__).with_name('check-normal-loader.py')))['check_image']


def load(directory):
    names = [name for name in IMAGES if (directory / name).is_file()]
    require(len(names) == 1, 'Expected one loader image')
    data = (directory / names[0]).read_bytes()
    require(f'{sha256(data).hexdigest()}  {names[0]}' in (directory / 'SHA256SUMS').read_text().splitlines(),
            'Loader checksum mismatch')
    if IMAGES[names[0]] == NORMAL:
        check_image(data)
    else:   # the compiler drops everything behind the deliberate hang
        require(data.startswith(b'ANDROID!') and len(data) <= 512 * 1024 and NORMAL.encode() in data and
                b'flash:\0' not in data, 'Unexpected watchdog test')
    return names[0], data


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
                                     allow_abbrev=False)
    parser.add_argument('directory', type=Path)
    parser.add_argument('--boot', action='store_true')
    args = parser.parse_args(argv)
    name, data = load(args.directory)
    print(f'{name}, {len(data):,} bytes, SHA256 {sha256(data).hexdigest()}')
    if not args.boot:
        return
    before = run_loader(data, versions=(INSTALLED, BRANDED), check_split=True)
    start = time.monotonic()
    watchdog = name == 'OpenFlip-lk2nd-watchdog.img'
    wanted = before if watchdog else NORMAL
    print('Started in RAM. ' + ('Press no key. The restart takes about a minute.' if watchdog else
                                'Expect the OpenFlip start screen.'), flush=True)
    # Give the old USB connection time to go away.
    time.sleep(3)
    while time.monotonic() - start < (120 if watchdog else 40):
        time.sleep(1)
        try:
            run_loader(versions=(wanted,), check_split=True)
        except LoaderNotReady:
            continue
        seconds = time.monotonic() - start
        require(not watchdog or seconds > 45, 'The phone was back too early for the watchdog')
        print(f'OPENFLIP_{"WATCHDOG" if watchdog else "NORMAL"}_RAM_OK {wanted} after {seconds:.0f} s')
        return
    raise SystemExit('The phone did not come back. Hold Power for 15 seconds, then report this.')


if __name__ == '__main__':
    main()
