"""Pictures and PDF pages with the real programs.

usage: python3 tests/media.py WORK [--rounds N] [--seed N] [--host COMMAND]

Builds openflip-media twice, once as on the phone, which confines itself, and once
with the address checker. Both read the files in tests/fixtures/media. Then come
thousands of damaged ones, files that want too much memory and a page that takes for
ever. tests/media-link.c does the same from the shell's side: it lists, shows, keeps
and deletes real files, and goes on when a file ends the process.

--host runs another build instead, such as the one for the phone in an emulator:
    --host "qemu-arm -L SYSROOT OUT/openflip-media --unconfined"
"""
import argparse
import mmap
import os
from pathlib import Path
import random
import re
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib

ROOT = Path(__file__).resolve().parents[1]
FILES = ROOT / 'tests/fixtures/media'
# As in native/media/link.h
ASK, ANSWER, SLOT = struct.Struct('<IBBBBiiiii64s'), struct.Struct('<IBBxxiiiiiiii'), 240 * 320 * 2
HELLO, LOOK, TEXT, THUMB, CODE = range(5)
OK, LOCKED, BROKEN, TOO_LARGE, STOPPED = range(5)
CHECKED = ['-O1', '-g', '-fsanitize=address']
os.environ['ASAN_OPTIONS'] = 'detect_leaks=0:allocator_may_return_null=1'


class Host:
    def __init__(self, command, errors=None):
        memory = os.memfd_create('media')
        os.ftruncate(memory, 3 * SLOT)
        self.memory = mmap.mmap(memory, 3 * SLOT)
        self.line, theirs = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        self.process = subprocess.Popen(command, stdin=theirs, stderr=errors)
        theirs.close()
        self.number = 0
        self.send(HELLO, memory)
        os.close(memory)

    def send(self, what, file=None, slot=0, turn=0, zoom=1, page=0, x=0, y=0, w=240, h=320, password=b''):
        self.number += 1
        packet = ASK.pack(self.number, what, slot, turn, zoom, page, x, y, w, h, password)
        socket.send_fds(self.line, [packet], [] if file is None else [file])

    def ask(self, what, path=None, wait=20, **how):
        """The answer as a dictionary, or None if the process ended."""
        try:
            if path is None:
                self.send(what, **how)
            else:
                with open(path, 'rb') as file:
                    self.send(what, file.fileno(), **how)
            self.line.settimeout(wait)
            packet = self.line.recv(200)
        except (BrokenPipeError, ConnectionResetError):
            return None
        if not packet:
            return None
        names = 'number result closer pages width height x y w h text'.split()
        answer = dict(zip(names, ANSWER.unpack(packet)))
        assert answer['number'] == self.number, 'An answer to another question'
        return answer

    def colour(self, answer, x, y, slot=0):
        """Which one it is at a place, from 0 to 1 in what was drawn"""
        at = slot * SLOT + 2 * (int(y * (answer['h'] - 1)) * answer['w'] + int(x * (answer['w'] - 1)))
        value, = struct.unpack_from('<H', self.memory, at)
        r, g, b = (value >> 11) * 8, (value >> 5 & 63) * 4, (value & 31) * 8
        return 'white' if min(r, g, b) > 200 else 'black' if max(r, g, b) < 60 else \
            max((r, 'red'), (g, 'green'), (b, 'blue'))[1]

    def words(self, answer, slot=2):
        return self.memory[slot * SLOT:slot * SLOT + answer['text']].decode()

    def end(self):
        self.line.close()
        return self.process.wait(10)


def fields(path):
    """The code on each page of ticket.pdf, as the rectangles that make.py drew it with."""
    pages = [re.findall(rb'(\d+) (\d+) 1 1 re', page) for page in path.read_bytes().split(b'endstream')[:3]]
    return [{(int(x), max(int(y) for _, y in page) - int(y)) for x, y in page} if page else set() for page in pages]


def codes(host):
    """Found on a page full of other things, and drawn alone, each field with the same whole number of pixels."""
    for page, dark in enumerate(fields(FILES / 'ticket.pdf')):
        a = host.ask(CODE, None if page else FILES / 'ticket.pdf', page=page, h=260)
        assert a['result'] == OK and a['pages'] == 3, (page, a)
        if not dark:
            assert not a['text'], a
            continue
        side = max(x for x, _ in dark) + 1
        assert a['text'] == side and (a['w'], a['h']) == (240, 260), (page, a)
        pixels = struct.unpack_from(f'<{a["w"] * a["h"]}H', host.memory)
        assert set(pixels) == {0, 0xFFFF}
        black = [(i % a['w'], i // a['w']) for i, colour in enumerate(pixels) if not colour]
        left, top, right = min(x for x, _ in black), min(y for _, y in black), max(x for x, _ in black) + 1
        scale = (right - left) // side
        assert (right - left) == scale * side and scale >= 2, (page, left, right, side)
        assert {((x - left) // scale, (y - top) // scale) for x, y in black} == dark and len(black) == len(dark) * scale ** 2, page
    a = host.ask(CODE, FILES / 'pages.pdf')
    assert a['result'] == OK and not a['text'], a


def formats(command):
    host = Host(command)
    for name in ('still.webp', 'still.png', 'still.gif', 'still.bmp', 'still.tif'):
        a = host.ask(LOOK, FILES / name)
        assert a['result'] == OK and (a['w'], a['h'], a['pages']) == (96, 64, 1), (name, a)
        assert (host.colour(a, .5, .2), host.colour(a, .5, .8)) == ('blue', 'red'), name
        a = host.ask(THUMB, FILES / name, slot=2, w=76, h=76)
        assert a['result'] == OK and (a['w'], a['h']) == (76, 76) and host.colour(a, .5, .1, 2) == 'blue', (name, a)
    a = host.ask(LOOK, FILES / 'moving.webp')    # The first of its pictures
    assert a['result'] == OK and host.colour(a, .5, .8) == 'red'
    a = host.ask(LOOK, FILES / 'clear.png')
    assert a['result'] == OK and host.colour(a, .5, .8) == 'white'

    # The camera's own small picture is read for the grid, but only there.
    photo = FILES / 'photo.jpg'
    a = host.ask(THUMB, photo, slot=2, w=76, h=76)
    assert a['result'] == OK and (host.colour(a, .5, .1, 2), host.colour(a, .5, .9, 2)) == ('green', 'red'), a
    a = host.ask(LOOK, photo)
    assert (a['w'], a['h'], a['width'], a['closer']) == (240, 320, 240, 1) and host.colour(a, .5, .1) == 'blue'
    # Turned to the right, what was above is at the right.
    a = host.ask(LOOK, turn=1)
    assert (a['w'], a['h']) == (240, 180) and (host.colour(a, .9, .5), host.colour(a, .1, .5)) == ('blue', 'red')
    a = host.ask(LOOK, zoom=4, x=9999, y=9999, slot=1)
    assert (a['width'], a['height'], a['x'], a['y']) == (960, 1280, 720, 960) and host.colour(a, .5, .5, 1) == 'red'
    a = host.ask(LOOK, zoom=4, y=-5)
    assert a['y'] == 0 and host.colour(a, .5, .5) == 'blue' and not a['closer'] or a['closer'], a

    a = host.ask(LOOK, FILES / 'pages.pdf', h=260)
    assert a['result'] == OK and a['pages'] == 3 and a['w'] == 240 and a['height'] >= a['h'], a
    a = host.ask(TEXT, page=2, slot=2)
    assert host.words(a) == 'Page 3 of the test\nIt goes on here.', host.words(a)
    assert host.ask(LOOK, page=3)['result'] == BROKEN
    assert host.ask(LOOK, page=1)['result'] == OK    # And goes on after that
    for password, result in ((b'', LOCKED), (b'wrong', LOCKED), (b'open it', OK), (b'open it', OK)):
        a = host.ask(LOOK, FILES / 'locked.pdf' if not password else None, password=password)
        assert a['result'] == result, (password, a)
    assert 'Page 1' in host.words(host.ask(TEXT, slot=2, password=b'open it'))
    codes(host)
    for name in ('make.py',):
        assert host.ask(LOOK, FILES / name)['result'] == BROKEN
    assert host.ask(LOOK, photo)['result'] == OK
    status = Path(f'/proc/{host.process.pid}/status').read_text()
    if '--unconfined' not in command:
        assert 'Seccomp:\t2' in status and 'NoNewPrivs:\t1' in status
    assert host.end() == 0
    print('OPENFLIP_MEDIA_FORMATS_OK')


def chunk(kind, body):
    return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body))


def greedy(command, folder):
    """Files that want more than there is, and one that never ends."""
    def png(name, side):
        rows = zlib.compressobj(9)
        body = b''.join(rows.compress(bytes(side // 8 + 1) * 256) for _ in range(side // 256)) + rows.flush()
        (folder / name).write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', side, side, 1, 0, 0, 0, 0))
                                    + chunk(b'IDAT', body) + chunk(b'IEND', b''))
    png('wide.png', 32000)
    (folder / 'cut.jpg').write_bytes((FILES / 'photo.jpg').read_bytes()[:12000])
    (folder / 'empty.pdf').write_bytes(b'%PDF-1.4\n')
    lines = zlib.compress(b'0 0 595 842 re f 9 9 500 800 re f\n' * 200_000)
    slow = (FILES / 'pages.pdf').read_bytes()
    start, end = slow.index(b'5 0 obj'), slow.index(b'6 0 obj')
    slow = slow[:start] + b'5 0 obj<</Length %d/Filter/FlateDecode>>stream\n' % len(lines) + lines + b'\nendstream endobj\n' + slow[end:]
    (folder / 'slow.pdf').write_bytes(slow)    # Its table of contents is wrong now, so that is mended too

    host = Host(command)
    a = host.ask(LOOK, folder / 'wide.png')
    assert a and a['result'] in (TOO_LARGE, BROKEN), a
    assert host.ask(LOOK, folder / 'empty.pdf')['result'] == BROKEN
    assert host.ask(LOOK, folder / 'cut.jpg')['result'] in (OK, BROKEN)
    # A newer question ends the drawing of a page.
    with open(folder / 'slow.pdf', 'rb') as file:
        host.send(LOOK, file.fileno())
    time.sleep(1.5)
    began = time.monotonic()
    host.send(LOOK, page=1)
    host.line.settimeout(20)
    answers = [ANSWER.unpack(host.line.recv(200))[:2] for _ in range(2)]
    assert answers[0][1] == STOPPED and answers[1] == (host.number, OK), answers
    took = time.monotonic() - began
    # And so does the end of the line.
    with open(folder / 'slow.pdf', 'rb') as file:
        host.send(LOOK, file.fileno())
    time.sleep(1)
    began = time.monotonic()
    assert host.end() == 0
    assert took < 3 and time.monotonic() - began < 3, (took, time.monotonic() - began)
    print(f'OPENFLIP_MEDIA_GREEDY_OK stopped in {took:.2f} s')


def damaged(command, folder, rounds, seed):
    """Ends are allowed, since that is what the process is for. A finding of the address checker isn't."""
    dice = random.Random(seed)
    sources = [f.read_bytes() for f in sorted(FILES.iterdir()) if f.suffix != '.py']
    log, victim = folder / 'errors', folder / f'damaged-{seed}'
    counts, host, errors = {}, None, log.open('w')
    for i in range(rounds):
        data = bytearray(dice.choice(sources))
        for _ in range(dice.choice((1, 2, 4, 16))):
            at = dice.randrange(len(data))
            how = dice.randrange(5)
            if how == 0:
                data[at] ^= 1 << dice.randrange(8)
            elif how == 1:
                data[at] = dice.choice((0, 1, 0x7F, 0x80, 0xFF))
            elif how == 2:
                data[at:at + 4] = dice.choice((b'\xff\xff\xff\xff', b'\0\0\0\0', b'\x7f\xff\xff\xff', b'9999'))
            elif how == 3:
                del data[at:at + dice.randrange(1, 40)]
            else:
                data[at:at] = data[dice.randrange(len(data)):][:dice.randrange(1, 40)]
            data = data or bytearray(b'?')
        victim.write_bytes(data)
        host = host or Host(command, errors)
        for what, how in ((LOOK, {}), (LOOK, {'zoom': 4, 'x': 200, 'y': 200, 'turn': i & 3}), (TEXT, {'slot': 2}), (CODE, {'page': i % 3}),
                          (THUMB, {'slot': 2, 'w': 76, 'h': 76})):
            a = host.ask(what, victim if what == THUMB or not how else None, password=b'open it', **how)
            counts[a['result'] if a else 'ended'] = counts.get(a['result'] if a else 'ended', 0) + 1
            if a:
                continue
            code = host.process.wait(10)
            if 'Sanitizer' in log.read_text(errors='replace') or code:
                kept = folder / f'finding-{seed}-{i}'
                kept.write_bytes(data)
                raise SystemExit(f'{log.read_text(errors="replace")[:3000]}\nExit {code}, round {i}, seed {seed}. '
                                 f'Run it with this seed again to get the file')
            host = None
            break
    if host:
        assert host.end() == 0
    print('OPENFLIP_MEDIA_DAMAGED_OK', rounds, {k: counts[k] for k in sorted(counts, key=str)})


def shell_side(work, host, folder):
    program = folder / 'media-link'
    subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-g', '-O1', '-fsanitize=address,undefined', '-DOPENFLIP_PC',
                    f'-I{ROOT}/native', ROOT / 'tests/media-link.c', *(ROOT / 'native/media' / f'{n}.c' for n in ('view', 'files', 'kind')),
                    '-pthread', '-o', program], check=True)
    home, card = folder / 'home', folder / 'card'
    for path in (home, card):
        path.mkdir()
    subprocess.run([program, FILES], check=True, timeout=50,
                   env=dict(os.environ, STATE_DIRECTORY=str(home), OPENFLIP_CARD=str(card), OPENFLIP_MEDIA=str(host)))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('work', type=Path)
    parser.add_argument('--rounds', type=int, default=3000)
    parser.add_argument('--seed', type=int, default=1)
    parser.add_argument('--host')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as folder:
        folder = Path(folder)
        if args.host:
            formats(args.host.split())
            return greedy(args.host.split(), folder)
        build = ['bash', ROOT / 'scripts/media-build.sh', args.work]
        subprocess.run([*build, '--fetch'], check=True)
        plain, checked = args.work / 'pc/media-confined', args.work / 'pc/media'
        subprocess.run([*build, plain, 'cc', '-O2'], check=True)
        subprocess.run([*build, checked, 'cc', *CHECKED], check=True)
        plain, checked = [str(plain / 'openflip-media')], [str(checked / 'openflip-media'), '--unconfined']
        subprocess.run([*plain, '--self-test'], check=True)
        formats(plain)
        formats(checked)
        greedy(plain, folder)
        shell_side(args.work, checked[0], folder)
        damaged(checked, folder, args.rounds, args.seed)


if __name__ == '__main__':
    sys.exit(main())
