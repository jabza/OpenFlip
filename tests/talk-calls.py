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
    a = sum(s * math.cos(2 * math.pi * hertz * i / RATE) for i, s in enumerate(samples))
    b = sum(s * math.sin(2 * math.pi * hertz * i / RATE) for i, s in enumerate(samples))
    return 2 * math.hypot(a, b) / len(samples) / (math.sqrt(2 * sum(s * s for s in samples) / len(samples)) or 1)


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

    def heard(self, hertz, seconds=.5):
        data = open(self.folder + '/out.raw', 'rb').read()
        samples = array.array('h', data[-int(RATE * seconds) * 2:])
        return strength(samples, hertz)

    def end(self):
        self.line.shutdown(socket.SHUT_RDWR)
        assert self.p.wait(5) == 0


WAYS = {'servers': [], 'relayed': False, 'little': False}


@contextlib.contextmanager
def pair(program, **ways):
    with tempfile.TemporaryDirectory(prefix='openflip-calls-') as d:
        ada, bo = Phone(program, 'ada', d + '/ada', 440), Phone(program, 'bo', d + '/bo', 1000)
        ada.other, bo.other = bo, ada
        for p in ada, bo: p.say(Ways=WAYS | ways)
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
        time.sleep(2.5)
        assert bo.heard(440) > .5 and ada.heard(1000) > .5, (bo.heard(440), ada.heard(1000))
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
        for phone, own, w, h in (ada, True, 44, 60), (bo, False, 240, 320):
            for _ in range(8):   # The white bar may be just there.
                shown = phone.waits(lambda x: 'Shown' in x and x['Shown']['own'] == own)['Shown']
                assert (shown['w'], shown['h']) == (w, h), shown
                upper, lower = colours(phone, own, w, h, shown['slot'])
                if upper[0] > 24 and upper[2] < 8 and lower[2] > 24 and lower[0] < 8: break
            else: raise AssertionError(f'{phone.name} sees {upper} {lower}')
        began, n = time.monotonic(), 0
        while time.monotonic() - began < 2: bo.waits(lambda x: 'Shown' in x); n += 1
        assert n > 20, f'{n} pictures in two seconds'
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


PARTS = [talk, see, refuse, both]
if __name__ == '__main__':
    for part in PARTS:
        if sys.argv[2:] and part.__name__ not in sys.argv[2:]: continue
        began = time.monotonic()
        part(os.path.abspath(sys.argv[1]))
        print(f'{part.__name__}: fine, {time.monotonic() - began:.1f} s', flush=True)
    print('OPENFLIP_TALK_CALLS_OK')
