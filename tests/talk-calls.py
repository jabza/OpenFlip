"""Two phones call each other: the process that carries a call, twice, with this script as the network between them.

    python3 tests/talk-calls.py OPENFLIP-CALLS [PART]

Sound comes from files and goes to files, and the packets take the way over this computer.
"""
import array, contextlib, json, math, mmap, os, socket, subprocess, sys, tempfile, threading, time

RATE, KEYS = 16000, {'ada': '05' + '01' * 32, 'bo': '05' + '02' * 32}


def tone(path, hertz, seconds=30):
    array.array('h', (int(9000 * math.sin(2 * math.pi * hertz * i / RATE) * (1 if i // 4000 % 2 else .3)) for i in range(RATE * seconds))).tofile(open(path, 'wb'))


def strength(samples, hertz):
    """How much of a tone there is, from 0 to 1"""
    if not len(samples): return 0
    a = sum(s * math.cos(2 * math.pi * hertz * i / RATE) for i, s in enumerate(samples))
    b = sum(s * math.sin(2 * math.pi * hertz * i / RATE) for i, s in enumerate(samples))
    return 2 * math.hypot(a, b) / len(samples) / (math.sqrt(2 * sum(s * s for s in samples) / len(samples)) or 1)


def heard(folder, hertz, seconds=.5):
    path = folder + '/out.raw'
    return strength(array.array('h', open(path, 'rb').read()[-int(RATE * seconds) * 2:]), hertz) if os.path.exists(path) else 0


def in_time(fits, look, patience=12):
    """A busy computer is late. And where the sound was stretched a little to hide that, a tone is out of step for a moment."""
    end = time.monotonic() + patience
    while not fits(got := look()):
        if time.monotonic() > end: raise AssertionError(got)
        time.sleep(.3)


class Phone:
    def __init__(self, program, name, folder, hertz):
        self.name, self.folder, self.words, self.more, self.screens = name, folder, [], threading.Condition(), {}
        os.mkdir(folder)
        tone(folder + '/in.raw', hertz)
        self.line, there = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        self.p = subprocess.Popen([program], stdin=there, env={**os.environ, 'OPENFLIP_CALLS_SOUND': folder, 'OPENFLIP_TALK_CAMERA': 'pretend'})
        there.close()
        self.other = None
        threading.Thread(target=self.listen, daemon=True).start()

    def listen(self):
        while True:
            try: data, fds, _, _ = socket.recv_fds(self.line, 1 << 18, 1)
            except OSError: return
            if not data: return
            word = json.loads(data)
            if 'Screen' in word if isinstance(word, dict) else False: self.screens[word['Screen']['own']] = mmap.mmap(fds[0], 0, prot=mmap.PROT_READ)
            if isinstance(word, dict) and 'Tell' in word: self.tell(word['Tell'])
            if isinstance(word, dict) and 'Signal' in word and self.other: self.other.say(Signal=word['Signal'])
            with self.more:
                self.words.append(word)
                self.more.notify_all()

    def tell(self, t):
        """To the other one, as the networks would"""
        self.say(Told={'id': t['id'], 'fine': True})
        if self.other: self.other.say(Hear={'who': self.name, 'id': t['id'], 'device': 1, 'part': t['part'], 'theirs': KEYS[self.name], 'mine': KEYS[self.other.name], 'age': 0})

    def say(self, *plain, **order):
        with contextlib.suppress(OSError): self.line.send(json.dumps(plain[0] if plain else order).encode())

    def waits(self, want, patience=15):
        def found():
            for i, w in enumerate(self.words):
                if want(w) if callable(want) else w == want:
                    del self.words[:i + 1]
                    return [w]
        with self.more:
            got = self.more.wait_for(found, patience)
        if not got: raise AssertionError(f'{self.name}: {want} did not come, only {json.dumps(self.words[-20:])[:1500]}')
        return got[0]

    def heard(self, hertz, seconds=.5): return heard(self.folder, hertz, seconds)

    def end(self):
        self.line.shutdown(socket.SHUT_RDWR)
        assert self.p.wait(5) == 0


WAYS = {'servers': [], 'relayed': False, 'little': False}


@contextlib.contextmanager
def pair(program, signal=True):
    with tempfile.TemporaryDirectory(prefix='openflip-calls-') as d:
        ada, bo = Phone(program, 'ada', d + '/ada', 440), Phone(program, 'bo', d + '/bo', 1000)
        ada.other, bo.other = bo, ada
        for p in (ada, bo) if signal else (): p.say(Ways=WAYS)
        try: yield ada, bo
        finally:
            for p in ada, bo:
                if p.p.poll() is None: p.p.kill()


def talk(program):
    with pair(program) as (ada, bo):
        ada.say(Dial={'who': 'bo', 'id': 77, 'video': False})
        bo.waits({'Rings': {'video': False}})
        ada.waits('RingsThere')
        bo.say('PickUp')
        for p in ada, bo: p.waits('Talks')
        in_time(lambda got: min(got) > .5, lambda: (bo.heard(440), ada.heard(1000)))
        assert ada.heard(440) < .2, ada.heard(440)
        ada.say(Mute=True)
        bo.waits({'Mute': True})
        time.sleep(1.5)
        assert bo.heard(440) < .2, bo.heard(440)
        ada.say(Mute=False)
        bo.waits({'Mute': False})
        bo.say('HangUp')
        ada.waits({'Over': 'HungUp'}); bo.waits({'Over': 'HungUp'})
        for p in ada, bo: p.end()


def colours(phone, own, w, h, slot):
    """What is in the middle of the upper and of the lower half: red, green and blue"""
    at = lambda x, y: int.from_bytes(phone.screens[own][(slot * 240 * 320 + y * w + x) * 2:][:2], 'little')
    return [(c >> 11, c >> 5 & 63, c & 31) for c in (at(w // 2, h // 4 + h // 32), at(w // 2, h * 3 // 4 + h // 32))]


def pictures(from_, to):
    """What the camera of one sees is on both, upright and in its colours."""
    for phone, own, w, h in (from_, True, 44, 60), (to, False, 240, 320):
        end = time.monotonic() + 12   # The first ones may be small, and the white bar may be just there.
        while True:
            shown = phone.waits(lambda x: 'Shown' in x and x['Shown']['own'] == own)['Shown']
            upper, lower = colours(phone, own, shown['w'], shown['h'], shown['slot'])
            if (shown['w'], shown['h']) == (w, h) and upper[0] > 24 and upper[2] < 8 and lower[2] > 24 and lower[0] < 8: break
            assert time.monotonic() < end, f'{phone.name} sees {shown} {upper} {lower}'
    began, n = time.monotonic(), 0
    while time.monotonic() - began < 2: to.waits(lambda x: 'Shown' in x); n += 1
    assert n > 20, f'{n} pictures in two seconds'


def see(program):
    """The camera is off until its owner turns it on, also in a video call."""
    with pair(program) as (ada, bo):
        ada.say(Dial={'who': 'bo', 'id': 78, 'video': True})
        bo.waits({'Rings': {'video': True}})
        bo.say('PickUp')
        for p in ada, bo: p.waits('Talks')
        time.sleep(1)
        assert not ada.screens and not bo.screens
        ada.say(Camera=True)
        ada.waits({'OwnCamera': True})
        bo.waits({'Camera': True})
        pictures(ada, bo)
        ada.say(Camera=False)
        bo.waits({'Camera': False})
        ada.say('HangUp')
        for p in ada, bo: p.waits({'Over': 'HungUp'}); p.end()


def refuse(program):
    """Declined, and hung up before anybody answers"""
    with pair(program) as (ada, bo):
        ada.say(Dial={'who': 'bo', 'id': 79, 'video': False})
        bo.waits({'Rings': {'video': False}})
        bo.say('HangUp')
        for p in ada, bo: p.waits(lambda w: 'Over' in w)
        bo.say(Dial={'who': 'ada', 'id': 80, 'video': False})
        ada.waits({'Rings': {'video': False}})
        bo.say('HangUp')
        for p in ada, bo: p.waits({'Over': 'HungUp'}); p.end()


def both(program):
    """Each calls the other at the same moment. One of the two calls stays, and rings."""
    with pair(program) as (ada, bo):
        ada.say(Dial={'who': 'bo', 'id': 81, 'video': False})
        bo.say(Dial={'who': 'ada', 'id': 82, 'video': False})
        end = time.monotonic() + 10
        while not (rings := [p for p in (ada, bo) if {'Rings': {'video': False}} in p.words]) and time.monotonic() < end: time.sleep(.02)
        assert len(rings) == 1, [p.words[-8:] for p in (ada, bo)]
        rings[0].say('PickUp')
        for p in ada, bo: p.waits('Talks')
        assert not [w for p in (ada, bo) for w in p.words if isinstance(w, dict) and 'Over' in w]
        ada.say('HangUp')
        for p in ada, bo: p.waits({'Over': 'HungUp'}); p.end()


def telegram(program):
    """The same with Telegram's engine, where the service has agreed on everything before"""
    with pair(program, signal=False) as (ada, bo):
        agreed = {'key': os.urandom(256).hex(), 'version': '11.0.0', 'more': '', 'direct': True, 'relays': [], 'connect': 30, 'quiet': 20}
        bo.say(Mute=True)
        for p in ada, bo: p.say(Begin={'agreed': {**agreed, 'outgoing': p is ada}, 'little': False})
        for p in ada, bo: p.waits('Talks')
        ada.waits({'Mute': True})
        time.sleep(2.5)
        in_time(lambda got: got[0] > .5 and got[1] < .2, lambda: (bo.heard(440), ada.heard(1000)))
        bo.say(Mute=False)
        ada.waits({'Mute': False})
        time.sleep(1.5)
        in_time(lambda got: got > .5, lambda: ada.heard(1000))
        assert not ada.screens and not bo.screens
        for from_, to in (ada, bo), (bo, ada):
            from_.say(Camera=True)
            to.waits({'Camera': True})
            pictures(from_, to)
        ada.say(Camera=False)
        bo.waits({'Camera': False})
        for p in ada, bo: p.end()


class Relay:
    """One of Telegram's. Each phone says hello with the call's 12 bytes and 4 of its own, and names the other one's 4 with all that it sends."""
    def __init__(self):
        self.at, self.passed = {}, 0
        self.s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        # This computer's own address in the network, since nobody looks for a way over 127.0.0.1
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as way:
            way.connect(('192.0.2.1', 9))
            self.s.bind((way.getsockname()[0], 0))
        threading.Thread(target=self.listen, daemon=True).start()

    def listen(self):
        with contextlib.suppress(OSError):
            while True:
                data, where = self.s.recvfrom(4096)
                if data[16:28] == b'\xff' * 12:
                    self.at[data[12:16]] = where
                    self.s.sendto(data[:16] + b'\xff' * 12 + bytes(16), where)
                elif data[12:16] in self.at:
                    self.passed += 1
                    self.s.sendto(data, self.at[data[12:16]])


def relayed(program):
    """Two phones that aren't meant to find each other, with one of Telegram's relays between them"""
    relay = Relay()
    host, port = relay.s.getsockname()
    with pair(program, signal=False) as (ada, bo):
        way = {'id': 1, 'host': host, 'port': port, 'user': 'reflector', 'password': os.urandom(16).hex(), 'turn': True, 'tcp': False}
        agreed = {'key': os.urandom(256).hex(), 'version': '11.0.0', 'more': '', 'direct': False, 'relays': [way], 'connect': 30, 'quiet': 20}
        for p in ada, bo: p.say(Begin={'agreed': {**agreed, 'outgoing': p is ada}, 'little': True})
        for p in ada, bo: p.waits('Talks')
        in_time(lambda got: min(got) > .5, lambda: (bo.heard(440), ada.heard(1000)))
        assert relay.passed > 50, relay.passed
        for p in ada, bo: p.end()
    relay.s.close()


PARTS = [talk, see, refuse, both, telegram, relayed]
if __name__ == '__main__':
    for part in PARTS:
        if sys.argv[2:] and part.__name__ not in sys.argv[2:]: continue
        began = time.monotonic()
        part(os.path.abspath(sys.argv[1]))
        print(f'{part.__name__}: fine, {time.monotonic() - began:.1f} s', flush=True)
    print('OPENFLIP_TALK_CALLS_OK')
