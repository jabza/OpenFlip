#!/usr/bin/env python3
"""The real service against Signal's own mock server, both on this PC. Nothing leaves it.

docs/messages.md says how to get both: talk-signal.py OPENFLIP-TALK WORK [PART...]
With OPENFLIP_CALLS=openflip-calls in the environment, they also call each other.
"""
import base64, importlib.util, json, os, queue, shutil, socket, sqlite3, subprocess, sys, tempfile, threading, time

SIGNAL, IN, ONLINE = 0, 3, 2
SENDING, SENT, DELIVERED, READ, FAILED = 1, 2, 3, 4, 5
WORDS, PHOTO, VIDEO, STICKER, VOICE, SOUND, FILE, PLACE, PERSON, POLL, GIF, CALL, NEWS, DELETED, UNKNOWN = range(15)
PICTURE = base64.b64decode(  # 48x36, from black to grey
    '/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDABQODxIPDRQSEBIXFRQYHjIhHhwcHj0sLiQySUBMS0dARkVQWnNiUFVtVkVGZIhlbXd7gYKBTmCNl4x9lnN+gXz/wAALCAAkADABAREA/8QAFgABAQEAAA'
    'AAAAAAAAAAAAAABQcG/8QAFRABAQAAAAAAAAAAAAAAAAAAAAP/2gAIAQEAAD8AycCECECECECEEvgQgQgQgQgQgl8CECECECECEEvgQgQgQgQgQgl8CECECECECEH/2Q==')
here = os.path.dirname(os.path.abspath(__file__))


class Lines:
    """What came, in order. Waits for the first that fits, and lets the others be."""
    def __init__(self): self.all, self.more = [], threading.Condition()
    def add(self, what):
        with self.more: self.all.append(what); self.more.notify_all()
    def first(self, fits, name, patience=15):
        end = time.monotonic() + patience
        with self.more:
            while True:
                for i, w in enumerate(self.all):
                    if fits(w): return self.all.pop(i)
                if not self.more.wait(max(0, end - time.monotonic())) and time.monotonic() >= end:
                    raise AssertionError(f'{name} did not come, only {json.dumps(self.all[-12:])[:3000]}')


class Trial:
    def __init__(self, program, work):
        self.program, self.dir = program, tempfile.mkdtemp(prefix='openflip-signal-')
        self.said, self.heard, self.log = Lines(), Lines(), []
        setup = self.dir + '/setup.json'
        local = {'NO_PROXY': 'localhost,127.0.0.1', 'no_proxy': 'localhost,127.0.0.1'}
        os.mkdir(self.dir + '/cdn')
        self.mock = subprocess.Popen(['node', here + '/talk-signal.js', setup], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=open(self.dir + '/mock.log', 'w'), text=True,
                                     env={**os.environ, **local, 'NODE_PATH': work + '/node_modules', 'CDN': self.dir + '/cdn', 'DEBUG': os.environ.get('DEBUG', 'mock:*')})
        threading.Thread(target=self.listen, daemon=True).start()
        self.heard.first(lambda w: w.get('ready'), 'The mock server')
        self.env = {**os.environ, **local, 'OPENFLIP_SIGNAL_TEST': setup}
        self.env |= {'OPENFLIP_CALLS_SOUND': self.dir + '/sound', 'OPENFLIP_TALK_CAMERA': 'pretend'}
        self.start()

    def listen(self):
        for line in self.mock.stdout: self.heard.add(json.loads(line))
    def start(self):
        os.makedirs(self.dir + '/talk', exist_ok=True)
        self.service = subprocess.Popen([self.program, self.dir + '/talk', self.dir + '/socket'], stderr=subprocess.PIPE, text=True, env=self.env)
        threading.Thread(target=lambda s: [self.log.append(l.rstrip()) for l in s.stderr], args=(self.service,), daemon=True).start()
        for _ in range(100):
            self.shell = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
            try: self.shell.connect(self.dir + '/socket'); break
            except OSError: time.sleep(.05)
        threading.Thread(target=self.read, args=(self.shell,), daemon=True).start()
        self.say('look')
    def read(self, shell):
        while True:
            try: data, fds, _, _ = socket.recv_fds(shell, 65536, 4)
            except OSError: return
            for fd in fds: os.close(fd)
            if not data: return
            self.said.add(data.decode().split('\n'))
    def stop(self, how=15):
        self.service.send_signal(how)
        code = self.service.wait(10)
        self.shell.close()
        if os.path.exists(self.dir + '/socket'): os.unlink(self.dir + '/socket')
        assert how != 15 or code == 0, code
    def end(self):
        self.stop(); self.mock.stdin.close(); self.mock.wait(5); shutil.rmtree(self.dir)

    # The shell
    def say(self, *words): self.shell.send('\n'.join(map(str, words)).encode())
    def account(self, name, **has):
        at = dict(link=2, online=3, trouble=4, step=5, way=6, other=7, digits=8, loading=9, wait=10, hint=11, name=12, number=13)
        return self.said.first(lambda w: w[0] == 'account' and w[1] == '0' and all(w[at[k]] == str(v) for k, v in has.items()), name)
    def give(self, path, *words):
        with open(path, 'rb') as f: socket.send_fds(self.shell, ['\n'.join(map(str, words)).encode()], [f.fileno()])
    # The records
    def rows(self, sql, *values):
        db = sqlite3.connect(f'file:{self.dir}/talk/chats.db?mode=ro', uri=True, timeout=3)
        try: return db.execute(sql, values).fetchall()
        finally: db.close()
    def until(self, sql, *values, want=None, patience=15):
        end = time.monotonic() + patience
        while True:
            got = self.rows(sql, *values)
            if (got == want) if want is not None else bool(got): return got
            if time.monotonic() > end: raise AssertionError(f'{sql} {values} stays {got}, not {want}')
            time.sleep(.02)
    def chat(self, key): return self.until('SELECT id FROM chat WHERE key = ?', key)[0][0]
    # The other people
    def do(self, what, **more):
        more = {**more, 'do': what}
        self.mock.stdin.write(json.dumps(more) + '\n'); self.mock.stdin.flush()
        got = self.heard.first(lambda w: w.get('did') == what, what)
        assert 'failed' not in got, got['failed']
        return got
    def hears(self, kind, by, name, **has): return self.heard.first(lambda w: w.get('heard') == kind and w['by'] == by and all(w.get(k) == v for k, v in has.items()), name)
    def now(self): self.last = max(getattr(self, 'last', 0) + 1, int(time.time() * 1000)); return self.last


def join(t):
    t.account('No account', link=1)
    t.say('join', SIGNAL, '07700 900001', 234)
    t.account('The puzzle', step=1)
    t.say('answer', SIGNAL, 1, 'signalcaptcha://signal-hcaptcha.x.registration.y')
    t.account('The code', step=2, trouble=0)
    t.say('answer', SIGNAL, 2, '123-456')
    t.account('A wrong code', step=2, trouble=4)
    t.say('answer', SIGNAL, 2, '111-111')
    t.account('The name', step=6)
    t.say('answer', SIGNAL, 6, 'Robin')
    a = t.account('The account', link=IN, online=ONLINE)
    assert a[12:14] == ['Robin', '+447700900001'], a


def meet(t):
    t.ada, t.bo = (t.do('person', name=n) for n in ('Ada', 'Bo'))
    me = [r[0] for r in sqlite3.connect(t.dir + '/talk/signal/session.db').execute("SELECT value FROM fact WHERE name = 'me'")]
    t.me = json.loads(me[0])
    t.do('phone', aci=t.me['aci'], profile=bytes(t.me['profile']).hex())


def words(t):
    at = t.now()
    t.do('text', who=0, text='Hello Robin', at=at, sealed=True)
    key = 's:' + t.ada['aci']
    t.until('SELECT text, state, kind, at, sender FROM message WHERE wid = ?', str(at), want=[('Hello Robin', 0, WORDS, at // 1000, key)])
    t.until('SELECT name FROM person WHERE key = ?', key, want=[('Ada',)])
    t.until('SELECT unread FROM chat WHERE key = ?', key, want=[(1,)])
    got = t.hears('receipt', 0, 'Ada learns that it came')
    assert (got['type'], got['timestamp'], got['sealed']) == (0, [at], True), got
    chat = t.chat(key)
    t.say('visible', 1, 1, 1); t.say('open', chat)
    t.say('send', chat, 0, 'Hello Ada')
    got = t.hears('message', 0, 'Ada hears', body='Hello Ada')
    assert got['profileKey'] == bytes(t.me['profile']).hex()
    mine, = t.until('SELECT id, wid FROM message WHERE text = ? AND state = ?', 'Hello Ada', SENT)
    assert int(mine[1]) == got['timestamp']
    t.do('read', who=0, list=[int(mine[1])], at=t.now())
    t.until('SELECT state FROM message WHERE id = ?', mine[0], want=[(DELIVERED,)])
    t.do('read', who=0, read=True, list=[int(mine[1])], at=t.now())
    t.until('SELECT state FROM message WHERE id = ?', mine[0], want=[(READ,)])


def doings(t):
    """What is done to messages, here and there"""
    key, ada, me = 's:' + t.ada['aci'], 0, t.me['aci']
    chat = t.chat(key)
    (theirs, at), = t.rows('SELECT id, wid FROM message WHERE text = ?', 'Hello Robin')
    (mine, wid), = t.rows('SELECT id, wid FROM message WHERE text = ?', 'Hello Ada')
    # Reactions
    t.do('text', who=ada, at=t.now(), react=dict(emoji='❤️', who=me, at=int(wid)))
    t.until('SELECT who, emoji FROM reaction WHERE message = ?', mine, want=[(key, '❤️')])
    t.do('text', who=ada, at=t.now(), react=dict(emoji='❤️', who=me, at=int(wid), remove=True))
    t.until('SELECT count(*) FROM reaction WHERE message = ?', mine, want=[(0,)])
    t.say('react', theirs, '👍')
    r = t.hears('message', ada, 'A reaction', body=None)['reaction']
    assert (r['emoji'], r['targetAuthorAciBinary'], r['targetSentTimestamp'], r.get('remove', False)) == ('👍', t.ada['aci'].replace('-', ''), int(at), False), r
    t.say('react', theirs, '')
    r = t.hears('message', ada, 'No reaction any more', body=None)['reaction']
    assert r['remove'] and r['emoji'] == '👍', r
    # Answers
    t.say('send', chat, theirs, 'An answer')
    q = t.hears('message', ada, 'An answer', body='An answer')['quote']
    assert (q['id'], q['authorAciBinary'], q['text']) == (int(at), t.ada['aci'].replace('-', ''), 'Hello Robin'), q
    at2 = t.now()
    t.do('text', who=ada, text='Back', at=at2, quote=dict(at=int(wid), who=me, text='Hello Ada'))
    t.until('SELECT quote, quote_sender, quote_text FROM message WHERE wid = ?', str(at2), want=[(wid, '', 'Hello Ada')])
    # Other words
    t.do('text', who=ada, text='Back again', at=t.now(), edit=at2)
    t.until('SELECT text, edited FROM message WHERE wid = ?', str(at2), want=[('Back again', 1)])
    t.say('edit', mine, 'Hello dear Ada')
    e = t.hears('edit', ada, 'Other words')
    assert (e['targetSentTimestamp'], e['dataMessage']['body']) == (int(wid), 'Hello dear Ada'), e
    # Taken back
    t.do('text', who=ada, at=t.now(), remove=at2)
    t.until('SELECT kind, text FROM message WHERE wid = ?', str(at2), want=[(DELETED, '')])
    t.say('delete', mine, 1)
    assert t.hears('message', ada, 'Taken back', body=None)['delete']['targetSentTimestamp'] == int(wid)
    # Long words
    text = 'So many words. ' * 400
    t.say('send', chat, 0, text)
    m = t.hears('message', ada, 'The long one')
    assert len(m['body']) == 2000 and m['attachments'][0]['contentType'] == 'text/x-signal-plain', m
    at3 = t.now()
    t.do('text', who=ada, text=text[:2000], at=at3, files=[dict(bytes=text.encode().hex(), type='text/x-signal-plain')])
    got, = t.until('SELECT text FROM message WHERE wid = ?', str(at3))
    assert got[0].strip() == text.strip(), len(got[0])
    # How long they stay
    t.do('text', who=ada, at=t.now(), timer=3600, turn=2, only=True)
    t.until('SELECT vanish FROM chat WHERE id = ?', chat, want=[(3600,)])
    t.say('send', chat, 0, 'Not for long')
    m = t.hears('message', ada, 'Not for long', body='Not for long')
    assert (m['expireTimer'], m['expireTimerVersion']) == (3600, 2), m
    t.say('vanish', chat, 0)
    m = t.hears('message', ada, 'For ever again', flags=2)
    assert (m.get('expireTimer', 0), m['expireTimerVersion']) == (0, 3), m


def files(t):
    key, ada = 's:' + t.ada['aci'], 0
    chat = t.chat(key)
    picture = PICTURE
    at = t.now()
    t.do('text', who=ada, text='Look', at=at, files=[dict(bytes=picture.hex(), type='image/jpeg', width=48, height=36), dict(bytes=b'Some words'.hex(), type='text/plain', name='words.txt')])
    (first, kind, text), = t.until('SELECT id, kind, text FROM message WHERE wid = ? AND file = 2', str(at))
    assert (kind, text) == (PHOTO, 'Look')
    (second, kind, name), = t.until('SELECT id, kind, name FROM message WHERE wid = ?', f'{at}/2')
    assert (kind, name) == (FILE, 'words.txt')
    t.say('fetch', second)
    t.until('SELECT file FROM message WHERE id = ?', second, want=[(2,)])
    assert open(f'{t.dir}/talk/files/{second}', 'rb').read() == b'Some words'
    assert open(f'{t.dir}/talk/files/{first}', 'rb').read() == picture
    with open(t.dir + '/picture.jpg', 'wb') as f: f.write(picture)
    t.give(t.dir + '/picture.jpg', 'pick')
    t.said.first(lambda w: w == ['picked', '1', '0'], 'The picture')
    t.say('picked', chat, 0, 'Mine')
    m = t.hears('message', ada, 'A picture', body='Mine')
    a, = m['attachments']
    assert a['contentType'] == 'image/jpeg' and a['width'] and a['height'], a
    got = bytes.fromhex(t.do('file', pointer=a)['bytes'])
    assert got[:3] == b'\xff\xd8\xff' and got[-2:] == b'\xff\xd9', got[:8]


def groups(t):
    ada, bo, me = t.ada['aci'], t.bo['aci'], t.me['aci']
    # One that somebody else made
    g = t.do('group', who=0, title='Walks', members=[0, 1], phone=True)
    key = 'g:' + g['master']
    at = t.now()
    t.do('text', who=1, text='Who comes along?', at=at, group=g['group'], sealed=True)
    t.until('SELECT sender, text FROM message WHERE wid = ?', str(at), want=[('s:' + bo, 'Who comes along?')])
    chat, name = t.until('SELECT id, name FROM chat WHERE key = ?', key)[0]
    assert name == 'Walks', name
    t.until('SELECT who FROM member WHERE chat = ? ORDER BY who', chat, want=sorted([('',), ('s:' + ada,), ('s:' + bo,)]))
    t.say('send', chat, 0, 'I do')
    for n in 0, 1:
        m = t.hears('message', n, 'The group hears', body='I do')
        assert m['groupV2']['masterKey'] == g['master'], m
    wid, = t.until('SELECT wid FROM message WHERE text = ? AND state = ?', 'I do', SENT)[0]
    for n in 0, 1:
        t.until('SELECT state FROM message WHERE wid = ?', wid, want=[(SENT,)])
        t.do('read', who=n, list=[int(wid)], at=t.now())
    t.until('SELECT state FROM message WHERE wid = ?', wid, want=[(DELIVERED,)])
    # Signal's apps seal a group's messages once for all, with a key that they share before.
    shared = t.do('share', who=0, at=t.now())['key_of']
    at = t.now()
    t.do('text', who=0, text='Sealed once', at=at, group=g['group'], sealed=True, key_of=shared)
    t.until('SELECT sender, text, chat FROM message WHERE wid = ?', str(at), want=[('s:' + ada, 'Sealed once', chat)])
    # One of the owner's own. Numbers are looked up in a place that the mock doesn't have.
    db = sqlite3.connect(t.dir + '/talk/signal/session.db', timeout=5)
    for p in t.ada, t.bo: db.execute('UPDATE person SET number = ?, found = ? WHERE key = ?', (p['number'], int(time.time()), 's:' + p['aci']))
    db.commit(); db.close()
    t.say('group', SIGNAL, 0, 'Dinner', '\n'.join(p['number'] for p in (t.ada, t.bo)))
    found = t.said.first(lambda w: w[0] == 'found' and w[2] not in ('0', ''), 'The new group')
    chat, key = t.until("SELECT id, key FROM chat WHERE name = 'Dinner'")[0]
    for n in 0, 1:
        m = t.hears('message', n, 'They are in', body=None)
        assert 'g:' + m['groupV2']['masterKey'] == key, m
    t.until('SELECT who, admin FROM member WHERE chat = ? ORDER BY who', chat, want=sorted([('', 1), ('s:' + ada, 0), ('s:' + bo, 0)]))
    t.say('group-name', chat, 'Supper')
    for n in 0, 1: assert t.hears('message', n, 'A new name', body=None)['groupV2']['groupChange']
    t.until('SELECT name FROM chat WHERE id = ?', chat, want=[('Supper',)])
    member, = t.until('SELECT id FROM person WHERE key = ?', 's:' + bo)[0]
    t.say('group-remove', chat, member)
    for n in 0, 1: assert t.hears('message', n, 'Somebody less', body=None)['groupV2']['groupChange']
    t.until('SELECT who FROM member WHERE chat = ? ORDER BY who', chat, want=sorted([('',), ('s:' + ada,)]))
    t.say('leave', chat)
    assert t.hears('message', 0, 'The owner goes', body=None)['groupV2']['groupChange']
    t.until('SELECT count(*) FROM member WHERE chat = ? AND who = ?', chat, '', want=[(0,)])


def trouble(t):
    """Without a connection, in the middle of something, and with rubbish"""
    key, ada = 's:' + t.ada['aci'], 0
    chat = t.chat(key)
    # The phone goes off while messages come. None may be lost, and none may come twice.
    sent = [t.now() for _ in range(30)]
    later = threading.Thread(target=lambda: (time.sleep(.05), t.service.kill()))
    for at in sent[:20]: t.do('later', who=ada, text=f'Number {at}', at=at, sealed=True)
    later.start(); later.join()
    t.stop(9)
    for at in sent[20:]: t.do('later', who=ada, text=f'Number {at}', at=at, sealed=True)
    t.start()
    t.account('Back again', link=IN, online=ONLINE)
    t.until("SELECT count(*), count(DISTINCT wid) FROM message WHERE text LIKE 'Number %'", want=[(30, 30)])
    assert [r[0] for r in t.rows("SELECT wid FROM message WHERE text LIKE 'Number %' ORDER BY rank, id")] == list(map(str, sent))
    # What can't be read is asked for once more.
    at = t.now()
    t.do('spoiled', who=ada, at=at)
    assert t.hears('unread', ada, 'It is asked for once more')['at'] == at
    # A connection that breaks comes back by itself.
    t.do('drop')
    t.account('Gone', online=1); t.account('Here again', online=ONLINE)
    at = t.now()
    t.do('text', who=ada, text='Still there?', at=at, sealed=True)
    t.until('SELECT text FROM message WHERE wid = ?', str(at), want=[('Still there?',)])
    t.say('send', chat, 0, 'Yes'); t.hears('message', ada, 'Yes', body='Yes')


def stranger(t):
    """Somebody who only has the number writes to it, and the owner answers."""
    cy = t.do('person', name='Cy')
    t.do('meet', who=2, pni=True)
    at = t.now()
    t.do('text', who=2, text='Is this Robin?', at=at, pni=True)
    t.until('SELECT text, sender FROM message WHERE wid = ?', str(at), want=[('Is this Robin?', 's:' + cy['aci'])])
    chat = t.chat('s:' + cy['aci'])
    t.say('send', chat, 0, 'It is')
    m = t.hears('message', 2, 'The answer', body='It is')
    assert m['pni'] and m['pni']['pni'] == t.me['pni'].replace('-', ''), m.get('pni')


def by_number(t):
    """The owner begins with a number. Whose account it is comes out with the first answer."""
    di = t.do('person', name='Di')
    db = sqlite3.connect(t.dir + '/talk/signal/session.db', timeout=5)
    db.execute('INSERT INTO person(key, number, found) VALUES(?, ?, ?)', ('s:' + di['pni'], di['number'], int(time.time()))); db.commit(); db.close()
    t.say('find', di['number'], 1)
    t.said.first(lambda w: w[0] == 'found' and w[2] not in ('0', ''), 'Di')
    chat = t.chat('s:' + di['pni'])
    t.say('send', chat, 0, 'Is this Di?')
    m = t.hears('message', 3, 'Di hears', body='Is this Di?')
    assert m['kind'] == 'PNI' and not m['sealed'], m
    t.do('meet', who=3)   # Her account answers, not her number, and it begins anew.
    at = t.now()
    t.do('signed', who=3, text='Yes, it is', at=at)
    t.until('SELECT chat, sender FROM message WHERE wid = ?', str(at), want=[(chat, 's:' + di['aci'])])
    t.until('SELECT key FROM chat WHERE id = ?', chat, want=[('s:' + di['aci'],)])
    t.until('SELECT name, number FROM person WHERE key = ?', 's:' + di['aci'], want=[('Di', di['number'])])
    t.say('send', chat, 0, 'Good')
    m = t.hears('message', 3, 'Di hears more', body='Good')
    assert m['kind'] == 'ACI' and m['sealed'], m


def puzzle(t):
    """Signal wants to know whether a person writes, before the phone may write to somebody new. What was written waits for that."""
    di = t.do('person', name='Di')
    t.do('meet', who=4)
    t.do('text', who=4, text='Who is this?', at=t.now(), key=False)
    chat = t.chat('s:' + di['aci'])
    t.do('limit', who=4)
    t.say('send', chat, 0, 'I am no robot')
    t.account('The puzzle', link=IN, step=1)
    t.said.first(lambda w: w[:2] == ['event', '4'], 'The owner hears of it')
    t.say('send', chat, 0, 'Nor was I ever')
    t.say('answer', SIGNAL, 1, 'signalcaptcha://signal-hcaptcha.x.challenge.wrong')
    t.account('A wrong answer', link=IN, step=1, trouble=4)
    assert [r[0] for r in t.rows("SELECT state FROM message WHERE text IN ('I am no robot', 'Nor was I ever')")] == [1, 1]
    t.say('answer', SIGNAL, 1, 'signalcaptcha://signal-hcaptcha.x.challenge.right')
    for text in 'I am no robot', 'Nor was I ever': t.hears('message', 4, text, body=text)
    t.until("SELECT count(*) FROM message WHERE text IN ('I am no robot', 'Nor was I ever') AND state = 2", want=[(2,)])
    assert t.said.all[-1][0] != 'account' or t.said.all[-1][5] == '0'


def calls(t):
    """The phone calls Ada and she calls back, with both engines and what Signal passes on between them."""
    program = os.environ.get('OPENFLIP_CALLS')
    if not program: return print('calls: without openflip-calls there are none')
    spec = importlib.util.spec_from_file_location('talk_calls', here + '/talk-calls.py')
    other = importlib.util.module_from_spec(spec); spec.loader.exec_module(other)
    me, ada = 's:' + t.me['aci'], t.ada['aci']
    keys = t.do('keys', who=0)
    os.mkdir(t.dir + '/sound'); other.tone(t.dir + '/sound/in.raw', 440)
    chat = t.chat('s:' + ada)

    class Ada(other.Phone):
        """Her engine. What it says goes through Signal."""
        def tell(self, w): threading.Thread(target=self.tell_all, args=(w,)).start()
        def tell_all(self, w):
            with turn: t.do('call', who=0, id=str(w['id']), part=w['part'], at=t.now())
            self.say(Told={'id': w['id'], 'fine': True})
        def hears(self):
            while not t.over:
                try: w = t.heard.first(lambda w: w.get('heard') == 'call' and w['by'] == 0, 'a call', 1)
                except AssertionError: continue
                for p in w['parts']: self.say(Hear={'who': me, 'id': int(p['id']), 'device': 1, 'part': p['part'], 'theirs': keys['theirs'], 'mine': keys['mine'], 'age': 0})

    def call(**has):
        at = dict(chat=2, state=3, end=4, video=5, camera=6, muted=7, their_camera=8, their_mute=9)
        return t.said.first(lambda w: w[0] == 'call' and w[2] == str(chat) and all(w[at[k]] == str(v) for k, v in has.items()), f'A call that is {has}')
    def record(*want): t.until('SELECT sender, video, seconds > 0, state FROM message WHERE kind = 11 ORDER BY id DESC LIMIT 1', want=[want])

    turn, t.over = threading.Lock(), False
    phone = Ada(program, 'ada', t.dir + '/ada', 1000)
    phone.say(Ways=other.WAYS)
    threading.Thread(target=phone.hears, daemon=True).start()
    try:
        t.say('dial', chat, 1)
        call(state=1, video=1, camera=0)
        phone.waits({'Rings': {'video': True}})
        call(state=2)
        phone.say('PickUp')
        call(state=5)
        phone.waits('Talks')
        time.sleep(2)
        other.in_time(lambda got: got > .5, lambda: phone.heard(440))
        phone.say(Camera=True)
        call(state=5, their_camera=1)
        t.said.first(lambda w: w == ['screen', '1'], 'Her picture')
        t.said.first(lambda w: w[:3] == ['shown', '240', '320'] and w[4] == '1', 'Her picture')
        t.say('call-camera', 1)
        phone.waits({'Camera': True})
        t.said.first(lambda w: w[0] == 'shown' and w[4] == '2', 'The small one')
        t.say('hang-up')
        phone.waits({'Over': 'HungUp'})
        call(state=7, end=0, camera=0)
        record('', 1, 1, SENT)
        call(state=0)

        # She calls back, is missed once, and answered once.
        phone.say(Dial={'who': me, 'id': 2 ** 63 + 5, 'video': False})
        call(state=3, video=0)
        phone.say('HangUp')
        call(state=7, end=0)
        t.said.first(lambda w: w[:3] == ['event', '2', str(chat)], 'A missed call')
        record('s:' + ada, 0, 0, 0)
        phone.waits({'Over': 'HungUp'})
        phone.say(Dial={'who': me, 'id': 91, 'video': False})
        call(state=3)
        t.say('pick-up')
        call(state=4); call(state=5)
        phone.waits('Talks')
        t.say('call-mute', 1)
        phone.waits({'Mute': True})
        phone.say('HangUp')
        call(state=7, end=0)
        record('s:' + ada, 0, 1, 0)
        phone.waits({'Over': 'HungUp'})
        phone.end()
        call(state=0)
    finally:
        t.over = True
        if phone.p.poll() is None: phone.p.kill()

    # Somebody whom the owner never wrote to can't make it ring.
    eve = t.do('person', name='Eve')
    who = 5
    t.do('meet', who=who)
    t.do('call', who=who, id='7', part={'Offer': {'video': False, 'opaque': '00'}}, at=t.now())
    t.heard.first(lambda w: w.get('heard') == 'call' and w['by'] == who and w['parts'] == [{'id': '7', 'part': {'Hangup': {'kind': 4, 'device': 1}}}], 'She may not')
    t.until('SELECT count(*) FROM message m JOIN chat c ON c.id = m.chat WHERE c.key = ? AND m.kind = 11', 's:' + eve['aci'], want=[(1,)])
    assert not any(w[0] == 'call' and w[2] != str(chat) for w in t.said.all), 'It rang'


def leave(t):
    t.say('sign-out', SIGNAL)
    t.account('Out', link=1)
    t.until('SELECT count(*) FROM message', want=[(0,)])
    for _ in range(100):
        if not os.path.exists(t.dir + '/talk/signal'): break
        time.sleep(.05)
    assert not os.path.exists(t.dir + '/talk/signal')


PARTS = [join, meet, words, doings, files, groups, trouble, stranger, by_number, puzzle, calls, leave]


def main():
    program, work, parts = sys.argv[1], os.path.abspath(sys.argv[2]), sys.argv[3:]
    t = Trial(program, work)
    try:
        for part in PARTS:
            began = time.monotonic()
            part(t)
            print(f'{part.__name__}: fine, {time.monotonic() - began:.1f} s', flush=True)
            if parts and part.__name__ == parts[-1]: break
        t.end()
    except BaseException:
        print('\n'.join(t.log[-30:]), file=sys.stderr)
        print(f'Everything is in {t.dir}', file=sys.stderr)
        t.service.kill(); t.mock.kill()
        raise
    print('OPENFLIP_TALK_SIGNAL_OK')


main()
