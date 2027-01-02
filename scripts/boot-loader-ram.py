"""Trial of the approved OpenFlip forced-Fastboot loader on the TA-1168.

Offline verification by default. --boot sends the checked image to RAM once,
then opens a fresh Fastboot connection to verify the new loader. A cold power
cycle returns to the installed diagnostic. No automatic reset or retransmit.
"""
import argparse
from hashlib import sha256
from pathlib import Path
import runpy
import struct
import time

from ram_fastboot import (BRANDED, INSTALLED, NORMAL, LoaderNotReady, OUT, require,
                          run_loader)

IMAGE = 'OpenFlip-lk2nd.img'
# Pin the reviewed Vector build, independently of the local build manifest.
# A new build needs review of the forced Fastboot config and splash symbols.
DIGEST = '4ee06d7db45d65f0f8d9cee1571ce65fd57af0713bbb6b9e68bac436bf84e97c'
QCDT = 'b546e588d3b892c91e0fd3078a49887db716cf229633589531b7b6562b8e3d1e'
SPLASH = 'b3b73f6bd15c57a256a4d27bc8012bf4c8211001f762c7bab7ec26c1827fdd49'
check_image = runpy.run_path(str(Path(__file__).with_name('check-openflip-loader.py')))['check']


def check_splash(data):
    # lk.sym: .rodata offsets from MEMBASE, plus one Android header page.
    start = 2048 + 0x4e6c8
    end = 2048 + 0x53928
    palette = data[end:end + 40]
    frame = bytearray()
    for length, index in struct.iter_unpack('BB', data[start:end]):
        require(length and index < 20, 'Invalid splash run')
        frame.extend(palette[2*index:2*index+2] * length)
    require(len(frame) == 240 * 320 * 2 and sha256(frame).hexdigest() == SPLASH,
            'Unexpected embedded splash')


def validate(data, manifest):
    require(sha256(data).hexdigest() == DIGEST, 'Not the approved forced-Fastboot image')
    entries = [line for line in manifest.splitlines() if line.endswith(IMAGE)]
    require(entries == [f'{DIGEST}  {IMAGE}'], 'Missing or ambiguous loader checksum')
    # The pinned board tree immediately precedes SEANDROIDENFORCE.
    qcdt = data[-22528-16:-16]
    require(sha256(qcdt).hexdigest() == QCDT, 'Unexpected board QCDT')
    check_splash(data)
    check_image(data, qcdt)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument('--boot', action='store_true', help='trial in RAM on the installed diagnostic')
    args = parser.parse_args(argv)
    directory = OUT / 'nokia-beatles/loader'
    data = (directory / IMAGE).read_bytes()
    validate(data, (directory / 'SHA256SUMS').read_text(encoding='ascii'))
    print(f'OPENFLIP_LOADER_PREFLIGHT_OK {len(data)} bytes, SHA256 {DIGEST}')
    if not args.boot:
        return

    run_loader(data, versions=(INSTALLED, NORMAL), check_split=True)
    print('RAM boot acknowledged. Waiting for the branded Fastboot interface.', flush=True)
    # Both stages use 18d1:d00d. Reopen after USB reset, requiring a distinct
    # version and the original virtual partition sizes. Retry absence only.
    for _ in range(30):
        time.sleep(1)
        try:
            version = run_loader(versions=(BRANDED,), check_split=True)
        except LoaderNotReady:
            continue
        print(f'OPENFLIP_LOADER_RAM_OK {version}, Nokia 2720 Flip, GC9305 v2, boot split verified')
        return
    raise SystemExit('No branded loader confirmed. Power-cycle and recheck the installed diagnostic.')


if __name__ == '__main__':
    main()
