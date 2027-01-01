"""Validate the OpenFlip loader against the board-validated QCDT from this build."""
import struct
from pathlib import Path
import sys


def check(data, qcdt):
    magic, size, addr, rd, _, second, _, _, page, tree = struct.unpack_from('<8s9I', data)
    if (magic, addr, rd, second, page) != (b'ANDROID!', 0x80008000, 1, 0, 2048):
        raise ValueError('Unexpected boot header')
    if not (0 < size < 512 * 1024) or len(data) > 512 * 1024:
        raise ValueError('Loader outside expected bounds')
    # lk2nd packs a one-byte dummy ramdisk padded to a full page.
    start = page + (size + page - 1) // page * page + page
    if data[start-page:start] != bytes(page):
        raise ValueError('Unexpected loader ramdisk')
    if not qcdt.startswith(b'QCDT') or tree != len(qcdt) or data[start:start+tree] != qcdt:
        raise ValueError('Board DTBs changed')
    if data[start+tree:] != b'SEANDROIDENFORCE':
        raise ValueError('Unexpected image trailer')
    if data[64:576].split(b'\0')[0] != b'lk2nd lk2nd.compatible=nokia,beatles lk2nd.display=on':
        raise ValueError('Unexpected board or display configuration')
    for marker in (b'openflip-beatles-diag\0', b'USB FASTBOOT', b'oem display-test',
                   b'Fastboot mode was forced with compile-time flag.'):
        if marker not in data[page:start]:
            raise ValueError('Missing diagnostic marker ' + repr(marker))
    if b'BANANARCHY' in data or b'bananarchy-beatles-diag' in data:
        raise ValueError('Reference branding still present')


if __name__ == '__main__':
    check(*(Path(p).read_bytes() for p in sys.argv[1:]))
    print('OPENFLIP_LOADER_OK, validated QCDT preserved')
