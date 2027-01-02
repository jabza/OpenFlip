"""Files of every kind with the real programs.

usage: python3 tests/media.py WORK [--rounds N] [--seed N] [--files FOLDER] [--host COMMAND]

Builds openflip-media twice, once as on the phone, which confines itself, and once
with the address checker. Both read the files in tests/fixtures/media. Then come
thousands of damaged ones, files that want too much memory and a page that takes for
ever. tests/media-link.c does the same from the shell's side: it lists, shows, keeps
and deletes real files, and goes on when a file ends the process.

--files adds the files in a folder to those that get damaged. Large ones from real
programs reach more than the small ones here.

--host runs another build instead, such as the one for the phone in an emulator:
    --host "qemu-arm -L SYSROOT OUT/openflip-media --unconfined"
"""
import argparse
import io
import mmap
import os
from pathlib import Path
import random
import re
import shutil
import socket
import struct
import subprocess
import sys
import tarfile
import tempfile
import time
import zipfile
import zlib

ROOT = Path(__file__).resolve().parents[1]
FILES = ROOT / 'tests/fixtures/media'
# As in native/media/link.h
ASK, ANSWER, SLOT = struct.Struct('<IBBBBBB6siiiiii64s'), struct.Struct('<IBBBBiiiiiiiiiiBB48s48sxx'), 240 * 320 * 2
HELLO, LOOK, TEXT, THUMB, TAKE, LINES, CODE, GO, HEAR, SEE = range(10)
OK, LOCKED, BROKEN, TOO_LARGE, STOPPED, STRANGE = range(6)
PICTURE, PAGES, BOOK, TABLE, WORDS, LIST, SOUND, FILM = range(8)
# What native/media/kind.c says about these endings
HINTS = {'.csv': 1, '.md': 2, '.html': 3, '.vcf': 4, '.ics': 4, '.cbz': 5, '.py': 6}
SAID = 'Zażółć gęślą jaźń, Größe, façade'
CHECKED = ['-O1', '-g', '-fsanitize=address']
os.environ['ASAN_OPTIONS'] = 'detect_leaks=0:allocator_may_return_null=1'


class Host:
    def __init__(self, command, errors=None, **more):
        memory = os.memfd_create('media')
        os.ftruncate(memory, 3 * SLOT)
        self.memory = mmap.mmap(memory, 3 * SLOT)
        self.line, theirs = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        self.process = subprocess.Popen(command, stdin=theirs, stderr=errors, env=os.environ | more)
        theirs.close()
        self.number = 0
        self.send(HELLO, memory)
        os.close(memory)

    def send(self, what, file=None, slot=0, turn=0, zoom=1, hint=0, page=0, x=0, y=0, w=240, h=320, room=0, password=b'',
             language=b'en', comma=0):
        self.number += 1
        packet = ASK.pack(self.number, what, slot, turn, zoom, hint, comma, language, page, x, y, w, h, room, password)
        socket.send_fds(self.line, [packet], [] if file is None else [file])

    def ask(self, what, path=None, wait=20, **how):
        """The answer as a dictionary, or None if the process ended."""
        try:
            if path is None:
                self.send(what, **how)
            else:
                with open(path, 'rb') as file:
                    self.send(what, file.fileno(), **{'hint': HINTS.get(Path(path).suffix, 0), **how})
            self.line.settimeout(wait)
            packet = self.line.recv(200)
        except (BrokenPipeError, ConnectionResetError):
            return None
        if not packet:
            return None
        names = 'number result closer form chip page pages width height x y w h text length sound sight title by'.split()
        answer = dict(zip(names, ANSWER.unpack(packet)))
        assert answer['number'] == self.number, 'An answer to another question'
        for name in ('title', 'by'):
            answer[name] = answer[name].split(b'\0')[0].decode(errors='replace')
        return answer

    def colour(self, answer, x, y, slot=0):
        """Which one it is at a place, from 0 to 1 in what was drawn"""
        at = slot * SLOT + 2 * (int(y * (answer['h'] - 1)) * answer['w'] + int(x * (answer['w'] - 1)))
        value, = struct.unpack_from('<H', self.memory, at)
        r, g, b = (value >> 11) * 8, (value >> 5 & 63) * 4, (value & 31) * 8
        return 'white' if min(r, g, b) > 200 else 'black' if max(r, g, b) < 60 else \
            max((r, 'red'), (g, 'green'), (b, 'blue'))[1]

    def heard(self, most=9600):
        """The next sound: when it begins, how many samples, and how high it is in Hz"""
        a = self.ask(HEAR, slot=2, room=most)
        assert a and a['result'] == OK and a['text'] <= most * 4, a
        left = struct.unpack_from(f'<{a["text"] // 2}h', self.memory, 2 * SLOT)[::2]
        rises = sum(1 for i, j in zip(left, left[1:]) if i < 0 <= j)
        return a['x'], len(left), round(rises * 48000 / max(1, len(left)), -1)

    def page_words(self, path, **how):
        """All that the pages of a document say"""
        said, page, pages = [], 0, 1
        while page < pages:
            a = self.ask(TEXT, path if not page else None, slot=2, page=page, h=260, **how)
            assert a and a['result'] == OK, (path, page, a)
            said.append(self.words(a))
            page, pages = page + 1, a['pages']
        return said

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
    # The same on a page like a railway's, whose lines come with their places. The phone finds its way by these.
    a = host.ask(CODE, FILES / 'eticket.pdf', h=240)
    assert a['result'] == OK and a['pages'] == 2 and a['text'] and (a['w'], a['h']) == (240, 240), a
    a = host.ask(LINES, slot=2)
    lines = [line.split('\t') for line in bytes(host.memory[2 * SLOT:2 * SLOT + a['text']]).decode().split('\n')]
    at = {words: (int(x), int(y), int(h)) for x, y, h, words in lines}
    assert a['result'] == OK and len(lines) == 26, lines
    assert at['York'] == (80, 531, 50) and abs(at['12 Jan 2027'][1] - at['YRK - BTN'][1]) < 3 and at['LNER'][0] < at['Coach B Seat 21A'][0], lines
    a = host.ask(CODE, FILES / 'pages.pdf')
    assert a['result'] == OK and not a['text'], a


def formats(command, folder):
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
    assert host.ask(LOOK, FILES / 'pages.pdf')['form'] == PAGES and host.ask(LOOK, photo)['form'] == PICTURE
    documents(host)
    tables(host)
    texts(host, folder)
    archives(host, folder)
    playing(host)
    assert host.ask(LOOK, photo)['result'] == OK
    status = Path(f'/proc/{host.process.pid}/status').read_text()
    if '--unconfined' not in command:
        assert 'Seccomp:\t2' in status and 'NoNewPrivs:\t1' in status
    assert host.end() == 0
    print('OPENFLIP_MEDIA_FORMATS_OK')


def playing(host):
    for name in ('film.mp4', 'film.mkv', 'film.webm', 'film.avi', 'film.3gp', 'film.wmv', 'film.mpg', 'film.mov', 'silent.webm', 'turned.mp4'):
        a = host.ask(LOOK, FILES / name)
        turned, silent = name == 'turned.mp4', name == 'silent.webm'
        assert a['result'] == OK and a['form'] == FILM and a['sight'] and a['sound'] != silent, (name, a)
        size = (240, 320) if turned else (240, 165) if name == 'film.3gp' else (240, 180) # H.263 has oblong dots
        assert (a['w'], a['h']) == size and abs(a['length'] - 2000) < 250, (name, a)
        above, below = ((.9, .5), (.1, .5)) if turned else ((.5, .1), (.5, .9))
        assert (host.colour(a, *above), host.colour(a, *below)) == ('blue', 'red'), name
        # A picture that is over is left out, so these are the ones of their time.
        for at, colour in ((500, 'blue'), (1500, 'green')):
            a = host.ask(SEE, x=at, slot=1)
            assert a['result'] == OK and a['w'] and at - 150 < a['x'] < at + 250, (name, at, a)
            assert (host.colour(a, *above, 1), host.colour(a, *below, 1)) == (colour, 'red'), (name, at)
        while (a := host.ask(SEE, x=a['x'] + 1, slot=1))['w']:
            pass
        a = host.ask(GO, x=0)
        across = host.ask(LOOK, turn=4)
        assert (across['w'], across['h']) == ((240, 320) if name != 'film.3gp' else (219, 320)), (name, across)
        assert a['x'] < 150 and host.colour(host.ask(SEE, x=0, turn=2), .5 if not turned else .1, .9 if not turned else .5) == 'blue', (name, a)
        if silent:
            assert host.heard()[1] == 0
            continue
        host.ask(GO, x=0)
        (when, count, _), (_, _, high) = host.heard(), host.heard() # It may begin with an encoder's silence
        assert when < 150 and count == 9600 and abs(high - 440) < 30, (name, when, count, high)
        a = host.ask(GO, x=1500, y=1)
        when, count, _ = host.heard()
        assert abs(when - a['x']) < 130 and a['x'] <= 1750 and count == 9600, (name, a, when, count)
        high = host.heard()[2]                # MP3 needs some of what came before, and is silent without
        assert abs(high - 880) < 40, (name, high)
    for name in ('song.mp3', 'song.m4a', 'song.ogg', 'song.opus', 'song.flac', 'song.wma', 'song.aac', 'song.wav'):
        a = host.ask(LOOK, FILES / name, room=50)
        assert a['result'] == OK and a['form'] == SOUND and a['sound'] and not a['sight'], (name, a)
        assert abs(a['length'] - 2000) < 200 or name == 'song.aac', (name, a)
        assert (a['title'], a['by']) == ('Evening', 'Ann') or name in ('song.aac', 'song.wav'), (name, a)
        cover = name in ('song.mp3', 'song.flac')
        assert (a['w'], a['h']) == ((50, 50) if cover else (0, 0)) and (not cover or host.colour(a, .5, .1) == 'green'), (name, a)
        total, end, tones = 0, 0, []
        while (piece := host.heard())[1]:
            assert abs(piece[0] - end) < 80 or not total, (name, piece, end)
            total, end = total + piece[1], piece[0] + piece[1] // 48
            tones.append(piece[2])
        assert abs(total - 96000) < 6000 and abs(tones[1] - 440) < 30 and abs(tones[-2] - 880) < 40, (name, total, tones)
        a = host.ask(GO, x=1200, y=1)
        assert abs(a['x'] - 1200) < 250 and abs((host.heard(), host.heard())[1][2] - 880) < 40, (name, a)
    # In tiles, and with a note to turn it
    a = host.ask(LOOK, FILES / 'phone.heic')
    assert a['result'] == OK and a['form'] == PICTURE and (a['w'], a['h']) == (213, 320), a
    assert (host.colour(a, .5, .1), host.colour(a, .5, .9)) == ('blue', 'red')
    a = host.ask(LOOK, zoom=4, x=0, y=9999)
    assert a['h'] == 320 and host.colour(a, .5, .5) == 'red', a
    a = host.ask(THUMB, FILES / 'film.mp4', slot=2, w=76, h=76)
    assert a['result'] == OK and host.colour(a, .5, .1, 2) == 'blue', a


def by_chip(plain, command, confined):
    """The phone's video decoder, and the processor after it. tests/chip-fake.c stands in for it."""
    def seen(host, name):
        said, chips = [], []

        def see(at):
            a = host.ask(SEE, x=at, slot=1)
            assert a and a['result'] == OK, (name, at, a)
            if a['w']:
                said.append((a['x'], a['w'], a['h'], host.memory[SLOT:SLOT + 2 * a['w'] * a['h']]))
                chips.append(a['chip'])
            return a
        a = host.ask(LOOK, FILES / name)
        assert a['result'] == OK and a['form'] == FILM, (name, a)
        while (a := see(a['x'] + 1))['w']:
            pass
        for to, onward in ((0, 0), (1200, 1), (300, 0), (1900, 1)):
            a = host.ask(GO, x=to, y=onward)
            said.append((to, a['x']))
            for _ in range(5):
                a = see(a['x'])
                a['x'] += 1
        return said, chips

    def same(a, b):
        if len(a) == 2 or a[:3] != b[:3]:
            return a == b
        # The same colours but for what rounding does
        pairs = list(zip(struct.unpack(f'<{len(a[3]) // 2}H', a[3]), struct.unpack(f'<{len(b[3]) // 2}H', b[3])))[::97]
        return all(abs((p >> s & 31) - (q >> s & 31)) <= 4 for p, q in pairs for s in (0, 6, 11))
    for name in ('film.mp4', 'silent.webm', 'turned.mp4', 'film.mkv'): # H.264, VP8 and, in the last one, HEVC
        host = Host(plain)
        want, _ = seen(host, name)
        host.end()
        for how in ('works', 'confined', 'fail:0', 'fail:7', 'fail:40', 'jump', 'stuck:20'):
            if how in ('confined', 'stuck:20') and name != 'film.mp4' or how != 'works' and name == 'film.mkv':
                continue
            host = Host(confined if how == 'confined' else command, OPENFLIP_CHIP=how)
            got, chips = seen(host, name)
            assert host.end() == 0, (name, how)
            assert len(got) == len(want), (name, how, len(got), len(want))
            for i, (a, b) in enumerate(zip(got, want)):
                assert same(a, b), (name, how, i, a[:3], b[:3])
            assert sum(chips) == (0 if name == 'film.mkv' else len(chips)) if how in ('works', 'confined') else sum(chips) < len(chips), (name, how, chips)


def documents(host):
    for name in ('report.docx', 'report.odt', 'report.doc', 'report.rtf'):
        said = '\n'.join(host.page_words(FILES / name))
        for part in ('Repair report', 'replaced', SAID.split(',')[0], 'façade', 'Open the back', 'Lift the hinge', 'Hinge', '12,50', 'The end.'):
            assert part in said.replace('\n', ' ').replace('  ', ' ') or part in said, (name, part, said)
        a = host.ask(LOOK, h=260)
        assert (a['form'], a['width'], a['w'], a['h']) == (BOOK, 240, 240, 260), (name, a)
        # The picture is on one of the pages.
        assert any(host.ask(LOOK, page=i, h=260)['result'] == OK and 'blue' in [host.colour(a, .5, y / 20) for y in range(20)]
                   for i in range(a['pages'])), name
    for name in ('talk.pptx', 'talk.odp', 'talk.ppt.gz'):
        said = host.page_words(FILES / name)
        assert len(said) == 2 and 'A flip phone' in said[0] and 'What it does' in said[1], (name, said)
    for name, parts in (('story.fb2', ('The lighthouse', 'jaźń')), ('page.html', ('Your order', 'façade', 'Shoes')), ('notes.md', ('Shopping', 'milk', 'eggs'))):
        said = host.page_words(FILES / name)
        assert len(said) == 1 and all(p in said[0] for p in parts) and '#' not in said[0] and 'no"' not in said[0], (name, said)
    # Larger letters make more pages, and what was read stays in view.
    book = FILES / 'story.epub'
    small = host.ask(LOOK, book, h=260)
    words = host.words(host.ask(TEXT, slot=2, page=5, h=260)).split('\n')[0]
    a = host.ask(LOOK, page=5, zoom=2, h=260)
    assert a['form'] == BOOK and a['pages'] > small['pages'] and a['page'] > 5 and a['closer'], a
    assert words.split('.')[0] in host.words(host.ask(TEXT, slot=2, page=a['page'], zoom=2, h=260)), (words, a)
    assert not host.ask(LOOK, page=a['page'], zoom=4, h=260)['closer']


def tables(host):
    for name in ('budget.xlsx', 'budget.ods', 'budget.xls'):
        a = host.ask(LOOK, FILES / name, h=260)
        assert (a['form'], a['pages'], a['title'], a['w']) == (TABLE, 2, 'Budget', 240) and a['width'] > 240, (name, a)
        b = host.ask(LOOK, page=1, h=260)
        assert b['title'] == 'Hours' and b['width'] < 240, (name, b)
        b = host.ask(LOOK, zoom=2, x=9999, h=260)
        assert abs(b['width'] - 2 * a['width']) < 3 and b['x'] == b['width'] - 240 and not b['closer'], (name, b)
    a = host.ask(LOOK, FILES / 'data.csv')
    assert (a['form'], a['pages'], a['title'], a['height']) == (TABLE, 1, '', 60) and a['width'] < 240, a


def texts(host, folder):
    def said(path, **how):
        a = host.ask(LOOK, path, **how)
        assert a['result'] == OK and a['form'] == WORDS, (path, a)
        return host.words(a, 0)
    assert said(FILES / 'polish.txt', language=b'pl').startswith('Zażółć gęślą jaźń. Proszę')
    assert said(FILES / 'utf16.txt') == SAID + '\n'
    assert said(FILES / 'ann.vcf') == 'Ann Example\n+15550100\nann@example.com\n\n'
    assert said(FILES / 'meeting.ics') == 'Meeting about the phone\n2026-01-02 10:00 UTC\n2026-01-02 11:00 UTC\nRoom 4, upstairs\n\n'
    assert said(FILES / 'note.txt.gz') == 'A packed note\n'
    assert said(FILES / 'make.py').startswith('"""Makes the files')
    # A long one comes in pages that end with a line, and nothing is lost between them.
    long, whole = folder / 'long.txt', ''.join(f'Line {i + 1} of a long text, größer.\n' for i in range(900))
    long.write_text(whole, encoding='utf-8')
    parts = [said(long)]
    for page in range(1, host.ask(LOOK)['pages']):
        parts.append(host.words(host.ask(LOOK, page=page), 0))
    assert ''.join(parts) == whole and len(parts) == 3 and all(p.endswith('\n') for p in parts)
    for body in (b'', bytes(range(256)) * 40, b'\x7fELF\2\1\1' + bytes(500)):
        long.write_bytes(body)
        a = host.ask(LOOK, long)
        assert a['result'] == (OK if not body else STRANGE), (body[:10], a)


def archives(host, folder):
    club, out = FILES / 'club.zip', folder / 'out'
    a = host.ask(LOOK, club)
    assert a['form'] == LIST, a
    names = [line.split('\t') for line in host.words(a, 0).splitlines()]
    assert [n[1] for n in names] == ['Packing list.txt', 'Photos/Hill.png', 'Größe/../../evil.txt', 'report.docx'], names
    def take(number, room=1000):
        with open(out, 'wb') as file:
            host.send(TAKE, file.fileno(), page=number, w=1, h=1, room=room)
        return ANSWER.unpack(host.line.recv(200))[1]
    assert take(int(names[1][0])) == OK and out.read_bytes() == (FILES / 'still.png').read_bytes()
    assert take(int(names[3][0])) == OK and out.read_bytes() == (FILES / 'report.docx').read_bytes()
    assert take(int(names[3][0]), room=1) == TOO_LARGE
    assert take(99) != OK and take(int(names[0][0])) == OK and out.read_bytes() == b'Tent\nTorch\n'
    assert take(int(names[2][0])) == OK and out.read_bytes() == b'up\n'    # Where it goes is for the shell to say
    # The archive is still open.
    assert host.ask(LOOK)['form'] == LIST
    packed = folder / 'some.tar.gz'
    long = 'a long name/' * 20 + 'b.md'
    for kind in (tarfile.PAX_FORMAT, tarfile.GNU_FORMAT, tarfile.USTAR_FORMAT):
        name = long if kind != tarfile.USTAR_FORMAT else long[72:]
        with tarfile.open(packed, 'w:gz', format=kind) as tar:
            tar.add(FILES / 'story.epub', name)
            tar.add(FILES, './Pictures', filter=lambda t: t if t.isdir() or t.name.endswith('still.png') else None)
        a = host.ask(LOOK, packed)
        assert a['form'] == LIST and host.words(a, 0) == f'0\t{name}\n1\tPictures/still.png\n', (kind, host.words(a, 0))
        assert take(1) == OK and out.read_bytes() == (FILES / 'still.png').read_bytes()
        assert take(0) == OK and out.read_bytes() == (FILES / 'story.epub').read_bytes()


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

    def packed(name, members, main=None):
        if main:
            kind = 'http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument'
            members = [('[Content_Types].xml', '<Types/>'), ('_rels/.rels', f'<Relationships><Relationship Id="a" Type="{kind}" Target="{main}"/></Relationships>')] + members
        with zipfile.ZipFile(folder / name, 'w', zipfile.ZIP_DEFLATED) as out:
            for path, body in members:
                out.writestr(path, body)
    # Documents that are small, but not what they unpack to or what they ask for
    w = '<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:body>'
    packed('large.docx', [('word/document.xml', w + '<w:p><w:r><w:t>' + 'word ' * 20_000_000)], 'word/document.xml')
    packed('deep.docx', [('word/document.xml', w + '<w:tbl><w:tr><w:tc>' * 50_000 + '<w:p/>')], 'word/document.xml')
    packed('many.docx', [('word/document.xml', w + '<w:p><w:r><w:t>a</w:t></w:r></w:p>' * 400_000 + '</w:body></w:document>')], 'word/document.xml')
    x = 'xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main"'
    def sheet(rows):
        return [('xl/workbook.xml', f'<workbook {x} xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"><sheets><sheet name="a" r:id="a"/></sheets></workbook>'),
                ('xl/_rels/workbook.xml.rels', '<Relationships><Relationship Id="a" Type="x/worksheet" Target="worksheets/a.xml"/></Relationships>'),
                ('xl/worksheets/a.xml', f'<worksheet {x}><sheetData>{rows}</sheetData></worksheet>')]
    packed('far.xlsx', sheet('<row r="1"><c r="A1"><v>1</v></c></row><row r="1048576"><c r="XFD1048576"><v>2</v></c></row>'), 'xl/workbook.xml')
    packed('full.xlsx', sheet(''.join(f'<row r="{i}">' + f'<c><v>{i}</v></c>' * 50 + '</row>' for i in range(1, 30_000))), 'xl/workbook.xml')
    (folder / 'cells.html').write_text('<table>' + '<tr><td colspan=9999 rowspan=9999>a' * 3000)
    (folder / 'nested.html').write_text('<div>' * 200_000 + 'a')
    (folder / 'nested.rtf').write_text('{\\rtf1 ' + '{\\b ' * 300_000 + 'a')
    (folder / 'name.vcf').write_text('BEGIN:VCARD\nTEL:1\nFN:' + 'a' * 3_000_000 + '\nEND:VCARD\n')
    (folder / 'wide.csv').write_text(';'.join('a' * 30 for _ in range(200_000)) + '\n')
    (folder / 'quotes.csv').write_text('"' * 2_000_001)
    (folder / 'quotes.md').write_text('>' * 50_000 + 'a\n' + '[' * 50_000 + '\n' + '|a' * 20_000 + '\n' + '|-' * 20_000 + '\n')
    packed('names.zip', [(f'{"folder/" * 20}{i}.txt', 'a') for i in range(30_000)])
    for name in ('large.docx', 'deep.docx', 'many.docx', 'far.xlsx', 'full.xlsx', 'cells.html', 'nested.html', 'nested.rtf', 'name.vcf', 'wide.csv', 'quotes.csv',
                 'quotes.md', 'names.zip'):
        host, began, a = Host(command), time.monotonic(), 'late'
        try:
            a = host.ask(LOOK, folder / name, h=260, wait=12)
        except TimeoutError:                  # The shell waits for 30 s. Then it hangs up, as the owner may at any time
            pass
        took, high = time.monotonic() - began, int(Path(f'/proc/{host.process.pid}/status').read_text().split('VmHWM:')[1].split()[0]) >> 10
        print(f'  {name:12} {a["result"] if isinstance(a, dict) else a} after {took:.1f} s with {high} MB')
        assert a and high < 150, name
        began = time.monotonic()
        assert host.end() == 0 and time.monotonic() - began < 3, name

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


def packed_again(data, dice, change):
    """A ZIP archive with one of its files changed. Otherwise the damage would only show that it can't be unpacked."""
    try:
        with zipfile.ZipFile(io.BytesIO(data)) as old:
            members = [(info, old.read(info)) for info in old.infolist()]
    except Exception:
        return data
    at, out = dice.randrange(len(members)), io.BytesIO()
    with zipfile.ZipFile(out, 'w') as new:
        for i, (info, body) in enumerate(members):
            new.writestr(info.filename, bytes(change(bytearray(body)) if i == at and body else body))
    return bytearray(out.getvalue())


def damaged(command, folder, rounds, seed, more):
    """Ends are allowed, since that is what the process is for. A finding of the address checker isn't."""
    dice = random.Random(seed)
    sources = [(f, f.read_bytes()) for f in sorted(FILES.iterdir()) + sorted(more.iterdir() if more else []) if f.is_file() and f.suffix != '.py']
    log, victim = folder / 'errors', folder / f'damaged-{seed}'
    counts, host, errors = {}, None, log.open('w')
    for i in range(rounds):
        source, whole = dice.choice(sources)
        data, pieces = bytearray(whole), re.findall(rb'<[^<>]{1,200}>|\\\\[a-z]+-?[0-9]*', whole[:200_000])

        def change(data, pieces=pieces):
            pieces = pieces or re.findall(rb'<[^<>]{1,200}>', data[:200_000])
            for _ in range(dice.choice((1, 2, 4, 16))):
                data = data or bytearray(b'?')
                at = dice.randrange(len(data))
                how = dice.randrange(7)
                if how == 0:
                    data[at] ^= 1 << dice.randrange(8)
                elif how == 1:
                    data[at] = dice.choice((0, 1, 0x7F, 0x80, 0xFF))
                elif how == 2:
                    data[at:at + 4] = dice.choice((b'\xff\xff\xff\xff', b'\0\0\0\0', b'\x7f\xff\xff\xff', b'9999', b'-1'))
                elif how == 3:
                    del data[at:at + dice.randrange(1, 40)]
                elif how == 4:
                    data[at:at] = data[dice.randrange(len(data)):][:dice.randrange(1, 40)]
                elif pieces:                  # A tag in another place, or a number that is another
                    found = re.compile(rb'<|\\\\' if how == 5 else rb'[0-9]+').search(data, at)
                    if found and how == 5:
                        data[found.start():found.start()] = dice.choice(pieces)
                    elif found:
                        data[found.start():found.end()] = dice.choice((b'0', b'-1', b'1', b'65536', b'2147483647', b'99999999999999999999', b'1e99'))
            return data

        data = packed_again(whole, dice, change) if whole[:2] == b'PK' and dice.random() < .85 else change(data)
        victim.write_bytes(data)
        host = host or Host(command, errors)
        # Mostly its own hint, and sometimes another
        hint = dice.randrange(7) if dice.random() < .1 else HINTS.get(source.suffix, 0)
        plays = False
        for what, how in ((LOOK, {}), (LOOK, {'zoom': 4, 'x': 200, 'y': 200, 'turn': i & 3}), (TEXT, {'slot': 2}), (LOOK, {'zoom': 2, 'page': 1, 'h': 260}),
                          (CODE, {'page': i % 3}), (LINES, {'slot': 2}), (TAKE, {}), (HEAR, {'slot': 2, 'room': 24000}), (SEE, {'x': 300}), (GO, {'x': dice.randrange(3000), 'y': i & 1}),
                          (SEE, {'x': 1500, 'turn': i & 3}), (HEAR, {'slot': 2, 'room': 38400}), (HEAR, {'slot': 2, 'room': 38400}),
                          (THUMB, {'slot': 2, 'w': 76, 'h': 76})):
            if what >= GO and not plays:
                continue
            if what == TAKE:
                if data[:2] != b'PK':
                    continue
                with open(folder / f'taken-{seed}', 'wb') as out:
                    how = {'file': out.fileno(), 'page': dice.randrange(6), 'room': 500}
                    a = host.ask(TAKE, **how)
            else:
                a = host.ask(what, victim if what == THUMB or not how else None, password=b'open it', hint=hint, **how)
            plays |= bool(a) and a['form'] in (SOUND, FILM)
            counts[a['result'] if a else 'ended'] = counts.get(a['result'] if a else 'ended', 0) + 1
            if a:
                continue
            code = host.process.wait(10)
            if 'Sanitizer' in log.read_text(errors='replace') or code:
                kept = Path(tempfile.gettempdir()) / f'finding-{seed}-{i}{source.suffix}'
                kept.write_bytes(data)
                raise SystemExit(f'{log.read_text(errors="replace")[:3000]}\nExit {code}, round {i}, seed {seed}. '
                                 f'From {source.name}. Run it with this seed again to get the file')
            host = None
            break
    if host:
        assert host.end() == 0
    print('OPENFLIP_MEDIA_DAMAGED_OK', rounds, {k: counts[k] for k in sorted(counts, key=str)})


def shell_side(work, host, folder):
    program = folder / 'media-link'
    subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-g', '-O1', '-fsanitize=address,undefined', '-DOPENFLIP_PC',
                    f'-I{ROOT}/native', ROOT / 'tests/media-link.c', *(ROOT / 'native/media' / f'{n}.c' for n in ('view', 'line', 'play', 'sound-fake', 'files', 'kind')),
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
    parser.add_argument('--files', type=Path)
    parser.add_argument('--host')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as folder:
        folder = Path(folder)
        if args.host:
            formats(args.host.split(), folder)
            return greedy(args.host.split(), folder)
        build = ['bash', ROOT / 'scripts/media-build.sh', args.work]
        subprocess.run([*build, '--fetch'], check=True)
        plain, checked = args.work / 'pc/media-confined', args.work / 'pc/media'
        with_chip = {}
        for where, flags in ((plain, ['-O2']), (checked, CHECKED)):
            fake = os.environ | {'OPENFLIP_CHIP_SOURCE': str(ROOT / 'tests/chip-fake.c')}
            subprocess.run([*build, where, 'cc', *flags], check=True, env=fake)
            with_chip[where] = str(shutil.copy(where / 'openflip-media', folder / f'chip-{where.name}'))
            subprocess.run([*build, where, 'cc', *flags], check=True)
        with_chip = [with_chip[checked], '--unconfined'], [with_chip[plain], '--film']
        plain, checked = [str(plain / 'openflip-media')], [str(checked / 'openflip-media'), '--unconfined']
        subprocess.run([*plain, '--self-test'], check=True)
        formats(plain, folder)
        formats(checked, folder)
        by_chip(plain, *with_chip)
        greedy(plain, folder)
        shell_side(args.work, checked[0], folder)
        damaged(checked, folder, args.rounds, args.seed, args.files)


if __name__ == '__main__':
    sys.exit(main())
