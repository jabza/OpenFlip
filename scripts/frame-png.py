"""Turn the shell's raw RGB565 frames in a folder into PNGs."""
from pathlib import Path
import struct
import sys
import zlib

WIDTH = 240


def chunk(kind, data):
    return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))


for path in sorted(Path(sys.argv[1]).glob('*.rgb565')):
    frame = path.read_bytes()
    pixels = struct.unpack(f'<{len(frame) // 2}H', frame)
    rows = bytearray()
    for start in range(0, len(pixels), WIDTH):
        rows.append(0)
        for p in pixels[start:start + WIDTH]:
            rows += bytes(((p >> 11) * 255 // 31, (p >> 5 & 63) * 255 // 63, (p & 31) * 255 // 31))
    header = struct.pack('>2I5B', WIDTH, len(pixels) // WIDTH, 8, 2, 0, 0, 0)
    path.with_suffix('.png').write_bytes(
        b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header) +
        chunk(b'IDAT', zlib.compress(bytes(rows), 9)) + chunk(b'IEND', b''))
