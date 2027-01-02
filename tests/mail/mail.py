"""Tests the network half of Mail against real servers on this PC.

    python3 tests/mail/mail.py [mails | calendars | service]

Needs Dovecot, Radicale, OpenSSL, dbus-daemon and the headers of libcurl, SQLite,
Expat, libical and libsystemd. Dovecot keeps the mails, Radicale the calendars, and
a few lines of Python take what is sent. Everything is made up and stays in one
folder that is removed again.
"""
import base64
import email
import email.policy
import imaplib
import os
from pathlib import Path
import pwd
import re
import shutil
import socket
import socketserver
import sqlite3
import ssl
import subprocess
import sys
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor
import urllib.error
import urllib.request
from datetime import date, datetime, timedelta, timezone
from email.message import EmailMessage

ROOT = Path(__file__).resolve().parents[2]
PASSWORD = 'correct "horse" \\ battery'
ME = "alex@example.com"
ROLES = ["INBOX", "Sent", "Drafts", "Archive", "Junk", "Trash"]


def port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def certificate(folder):
    run = lambda *args: subprocess.run(["openssl", *args], check=True, capture_output=True, cwd=folder)
    run("req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", "key.pem", "-out", "cert.pem", "-days", "2",
        "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost")


def dovecot(folder, number, move=True):
    user = pwd.getpwuid(os.getuid()).pw_name if os.getuid() else "nobody"
    mail = folder / "mail"
    mail.mkdir()
    (folder / "users").write_text(f"{ME}:{{PLAIN}}{PASSWORD}\n")
    capability = "" if move else "imap_capability = IMAP4rev1 LITERAL+\n"
    boxes = "".join(f'mailbox {name} {{\n auto = create\n special_use = \\{use}\n}}\n'
                    for name, use in (("Sent", "Sent"), ("Archive", "Archive"), ("Junk", "Junk"), ("Trash", "Trash")))
    ids = pwd.getpwnam(user)
    (folder / "dovecot.conf").write_text(f"""
base_dir = {folder}/run
state_dir = {folder}/run
log_path = {folder}/dovecot.log
protocols = imap
listen = 127.0.0.1
ssl = required
ssl_cert = <{folder}/cert.pem
ssl_key = <{folder}/key.pem
mail_location = maildir:{mail}/%u
mail_uid = {ids.pw_uid}
mail_gid = {ids.pw_gid}
first_valid_uid = 1
auth_mechanisms = plain
default_login_user = {user}
default_internal_user = {user}
default_internal_group = {__import__('grp').getgrgid(ids.pw_gid).gr_name}
passdb {{
  driver = passwd-file
  args = scheme=PLAIN username_format=%u {folder}/users
}}
userdb {{
  driver = static
  args = uid={ids.pw_uid} gid={ids.pw_gid} home={mail}/%u
}}
service imap-login {{
  chroot =
  inet_listener imap {{
    port = 0
  }}
  inet_listener imaps {{
    port = {number}
    ssl = yes
  }}
}}
service anvil {{
  chroot =
}}
{capability}
namespace inbox {{
  inbox = yes
  {boxes}
}}
""")
    for path in (mail,):
        os.chown(path, ids.pw_uid, ids.pw_gid)
    return subprocess.Popen(["dovecot", "-F", "-c", folder / "dovecot.conf"])


class Smtp(socketserver.StreamRequestHandler):
    """Takes a mail as a provider would, or says no."""
    got, refuse, silent = [], None, False

    def handle(self):
        say = lambda text: self.wfile.write(text.encode() + b"\r\n")
        say("220 ready")
        sender, people = None, []
        while line := self.rfile.readline():
            word = line.decode().strip()
            if word.startswith("EHLO"):
                self.wfile.write(b"250-hello\r\n250-SIZE 1000\r\n250 AUTH PLAIN\r\n")
            elif word.startswith("AUTH PLAIN "):
                good = base64.b64decode(word[11:]).decode().split("\0")[1:] == [ME, PASSWORD]
                say("235 good" if good else "535 bad")
            elif word.startswith("MAIL"):
                sender = word[11:-1]
                say("250 ok")
            elif word.startswith("RCPT"):
                people.append(word[9:-1])
                say(Smtp.refuse or "250 ok")
            elif word == "DATA":
                say("354 go")
                lines = []
                while (line := self.rfile.readline()) != b".\r\n":
                    lines.append(line[1:] if line.startswith(b".") else line)
                Smtp.got.append((sender, people, b"".join(lines)))
                if Smtp.silent:
                    return
                say("250 queued")
            else:
                say("221 bye")
                return


class Tls(socketserver.ThreadingTCPServer):
    daemon_threads = allow_reuse_address = True

    def __init__(self, number, handler, folder):
        super().__init__(("127.0.0.1", number), handler)
        self.context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.context.load_cert_chain(folder / "cert.pem", folder / "key.pem")

    def get_request(self):
        peer, address = self.socket.accept()
        return self.context.wrap_socket(peer, server_side=True), address

    def handle_error(self, request, address):
        pass


class Calendars:
    """Radicale, and a second way in to look at what it has."""
    def __init__(self, folder):
        self.port = port()
        self.url = f"https://localhost:{self.port}/{ME}/main/"
        (folder / "people").write_text(f"{ME}:{PASSWORD}\n")
        (folder / "radicale").write_text(f"""[server]
hosts = localhost:{self.port}
ssl = True
certificate = {folder}/cert.pem
key = {folder}/key.pem
[auth]
type = htpasswd
htpasswd_filename = {folder}/people
htpasswd_encryption = plain
delay = 0
[storage]
filesystem_folder = {folder}/calendars
""")
        self.context = ssl.create_default_context(cafile=folder / "cert.pem")
        self.server = subprocess.Popen([sys.executable, "-m", "radicale", "--config", folder / "radicale"], stderr=open(folder / "radicale.log", "w"))
        for _ in range(100):
            try:
                self.do("MKCALENDAR", self.url, """<c:mkcalendar xmlns:d="DAV:" xmlns:c="urn:ietf:params:xml:ns:caldav"><d:set><d:prop>
                    <d:displayname>Home &amp; work</d:displayname></d:prop></d:set></c:mkcalendar>""")
                return
            except OSError as e:
                if isinstance(e, urllib.error.HTTPError):
                    raise
                time.sleep(0.1)
        sys.exit((folder / "radicale.log").read_text())

    def do(self, method, url, body="", kind="application/xml"):
        login = base64.b64encode(f"{ME}:{PASSWORD}".encode()).decode()
        ask = urllib.request.Request(url, body.encode() or None, {"Authorization": f"Basic {login}", "Content-Type": kind}, method=method)
        return urllib.request.urlopen(ask, context=self.context).read().decode()

    def put(self, name, *lines, inside=()):
        """A file with one event or more, each a list of lines."""
        events = "".join("BEGIN:VEVENT\r\nDTSTAMP:20270101T000000Z\r\n" + "".join(l + "\r\n" for l in event) + "END:VEVENT\r\n" for event in (lines, *inside))
        self.do("PUT", self.url + name, "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:x\r\n" + BERLIN + events + "END:VCALENDAR\r\n", "text/calendar")

    def all(self):
        """The unfolded texts of all events there."""
        return self.do("GET", self.url).replace("\r\n ", "").replace("\r\n", "\n").split("BEGIN:VEVENT")[1:]


BERLIN = """BEGIN:VTIMEZONE
TZID:Europe/Berlin
BEGIN:DAYLIGHT
TZOFFSETFROM:+0100
TZOFFSETTO:+0200
DTSTART:19700329T020000
RRULE:FREQ=YEARLY;BYMONTH=3;BYDAY=-1SU
END:DAYLIGHT
BEGIN:STANDARD
TZOFFSETFROM:+0200
TZOFFSETTO:+0100
DTSTART:19701025T030000
RRULE:FREQ=YEARLY;BYMONTH=10;BYDAY=-1SU
END:STANDARD
END:VTIMEZONE
""".replace("\n", "\r\n")


def build(folder):
    flags = subprocess.check_output([os.environ.get("PKG_CONFIG", "pkg-config"), "--cflags", "--libs", "libcurl", "sqlite3", "libical", "expat", "libsystemd"], text=True).split()
    library = ("mime", "wire", "imap", "smtp", "store", "sync", "ics", "dav", "web")
    programs = {"driver": ("driver",), "service": ("service", "change", "find"), "shell": ("shell", "link")}
    alone = {"mime": "test_mime", "ics": "test_ics"}    # The formats by themselves, with damaged mails and events
    source = [next(ROOT / place / f"{name}.c" for place in ("native/mail", "tests/mail") if (ROOT / place / f"{name}.c").exists())
              for name in (*library, *(name for names in programs.values() for name in names))]
    tests = [(ROOT / f"tests/mail/{name}.c", f"{test}.o") for name, test in alone.items()]
    sanitize = SANITIZE or ["-O2"]
    def compile_one(what):
        path, target = what
        subprocess.run([CC, "-std=c11", "-Wall", "-Wextra", "-Werror", "-O1", "-g", *sanitize, "-D_FILE_OFFSET_BITS=64", "-DMAIL_TEST", "-DMAIL_IDLE=2", '-DMAIL_FOLDER="phone"',
                        f"-I{ROOT}/native", "-c", path, *flags, "-o", folder / target], check=True)
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        list(pool.map(compile_one, [*((path, f"{path.stem}.o") for path in source), *tests]))
    for name, names in programs.items():
        subprocess.run([CC, *sanitize, *(folder / f"{one}.o" for one in (*library, *names)), *flags, "-pthread", "-o", folder / name], check=True)
    for name, test in alone.items():
        subprocess.run([CC, *sanitize, folder / f"{test}.o", folder / "mime.o", *([folder / "ics.o"] if name == "ics" else []), *flags, "-o", folder / test], check=True)
    if EMULATOR:
        for name in (*programs, *alone.values()):
            (folder / name).rename(folder / f"{name}.there")
            (folder / name).write_text(f'#!/bin/sh\nexec {EMULATOR} {folder / name}.there "$@"\n')
            (folder / name).chmod(0o755)


def formats(folder):
    for name, *words in FORMATS:
        done = subprocess.run([folder / f"test_{name}", *words], capture_output=True, text=True)
        if done.returncode:
            sys.exit(done.stdout[-2000:] + done.stderr[-4000:])
        print(name, "ok", flush=True)


def letter(subject, text, sender="Anna Berg <anna@example.com>", to=ME, html=None, files=(), **headers):
    m = EmailMessage(policy=email.policy.SMTP)
    m["Subject"], m["From"], m["To"], m["Message-ID"] = subject, sender, to, f"<{abs(hash(subject))}@example.com>"
    for name, value in headers.items():
        m[name.replace("_", "-")] = value
    m.set_content(text)
    if html:
        m.add_alternative(html, subtype="html")
    for name, kind, data in files:
        m.add_attachment(data, maintype=kind.split("/")[0], subtype=kind.split("/")[1], filename=name)
    return m.as_bytes()


class Test:
    def __init__(self, folder):
        self.folder, self.imap, self.smtp, self.peak = folder, port(), port(), 0
        self.env = dict(os.environ, TZ="CET-1CEST,M3.5.0,M10.5.0/3", OPENFLIP_MAIL_CA=str(folder / "cert.pem"), ASAN_OPTIONS="detect_leaks=1")
        (folder / "phone").mkdir()
        self.calendars = Calendars(folder)
        self.server = None
        self.start()
        threading.Thread(target=Tls(self.smtp, Smtp, folder).serve_forever, daemon=True).start()

    def start(self, move=True):
        if self.server:
            self.server.terminate()
            self.server.wait()
            shutil.rmtree(self.folder / "mail")
        self.server = dovecot(self.folder, self.imap, move)
        for _ in range(50):
            try:
                self.there = self.login()
                return
            except OSError:
                time.sleep(0.1)
        sys.exit((self.folder / "dovecot.log").read_text())

    def login(self):
        context = ssl.create_default_context(cafile=self.folder / "cert.pem")
        there = imaplib.IMAP4_SSL("localhost", self.imap, ssl_context=context)
        there.authenticate("PLAIN", lambda _: f"\0{ME}\0{PASSWORD}".encode())
        return there

    def put(self, mail, box="INBOX", flags="", when=None):
        good, said = self.there.append(box, flags, imaplib.Time2Internaldate(when or time.time()), mail)
        assert good == "OK", said

    def flags(self, box="INBOX"):
        if self.there.select(box)[1] == [b"0"]:
            return []
        return [b"\\Seen" in a for a in self.there.fetch("1:*", "(FLAGS)")[1]]

    def drive(self, *steps):
        ran = subprocess.run([self.folder.parent / "driver", "account", "1", *map(str, steps)], env=self.env, cwd=self.folder, capture_output=True, text=True, timeout=60)
        if ran.returncode or "ERROR" in ran.stderr or "runtime error" in ran.stderr:
            sys.exit(f"{steps}\n{ran.stdout}{ran.stderr}")
        self.said = ran.stderr
        self.peak = max(self.peak, int(ran.stderr.rsplit("peak ", 1)[1].split()[0]) >> 10)
        if "DEBUG" in os.environ:
            print(steps, ran.stdout, ran.stderr)
        return ran.stdout.split("\n")[1:-1]

    def ask(self, sql, *values):
        with sqlite3.connect(self.folder / "phone/mail.db") as db:
            db.execute("PRAGMA foreign_keys=ON")
            return db.execute(sql, values).fetchall()

    def one(self, sql, *values):
        rows = self.ask(sql, *values)
        assert len(rows) == 1, (sql, values, rows)
        return rows[0] if len(rows[0]) > 1 else rows[0][0]

    def text(self, subject):
        number = self.one("SELECT id FROM mails WHERE subject=? AND role=0", subject)
        assert self.drive("text", number)[-1] == "text 0", subject
        return self.one("SELECT text FROM texts WHERE mail=?", number)


SANITIZE = os.environ.get("SANITIZE", "-fsanitize=address,undefined").split()  # Empty for how much memory it takes

CC, EMULATOR = os.environ.get("CC", "cc"), os.environ.get("EMULATOR")          # For another processor


def same(got, want):
    assert got == want, f"\n got {got!r}\nwant {want!r}"


def reading(t):
    picture, paper = os.urandom(700_000), b"%PDF-1.4\n" + os.urandom(3000)
    page = ("<html><style>p{}</style><body><p>Hello <b>Alex</b></p><p>See <a href='https://example.org/a?b=1&amp;c=2'>the plan</a>.</p>"
            "<div style='display:none'>hidden</div></body></html>")
    t.put(letter("First one", "Hello\n\nworld"), when=1798000000)
    t.put(letter("Grüße aus Köln", "Viele Grüße,\nJörg", "Jörg Ölmann <joerg@example.org>"), when=1798000100)
    t.put(letter("Photos", "Look", files=[("Lake.jpg", "image/jpeg", picture), ("Übersicht, Teil 1.pdf", "application/pdf", paper)],
                 to=f"{ME}, Ben Okafor <ben@example.org>"), when=1798000200)
    t.put(letter("Newsletter", "https://example.org/" + "x" * 90, html=page), flags="\\Seen", when=1798000300)
    t.put(b"From: x@example.com\r\nSubject: Old charset\r\nContent-Type: text/plain; charset=iso-8859-15\r\n"
          b"Content-Transfer-Encoding: 8bit\r\n\r\nF\xfcnf \xa4\r\n", when=1798000400)
    t.put(b"From: y@example.com\r\nSubject: Nothing\r\n\r\n", when=1798000500)
    same(t.drive("sync", 0), ["arrived 0 sync 0"])
    same(t.ask("SELECT subject, unread, name, address, many, text_is, time FROM mails ORDER BY time"), [
        ("First one", 1, "Anna Berg", "anna@example.com", 0, 0, 1798000000000),
        ("Grüße aus Köln", 1, "Jörg Ölmann", "joerg@example.org", 0, 0, 1798000100000),
        ("Photos", 1, "Anna Berg", "anna@example.com", 1, 0, 1798000200000),
        ("Newsletter", 0, "Anna Berg", "anna@example.com", 0, 0, 1798000300000),
        ("Old charset", 1, "", "x@example.com", 0, 0, 1798000400000),
        ("Nothing", 1, "", "y@example.com", 0, 0, 1798000500000)])
    same(t.text("First one"), "Hello\n\nworld")
    same(t.text("Grüße aus Köln"), "Viele Grüße,\nJörg")
    same(t.text("Newsletter"), "Hello Alex\n\nSee the plan.")
    same(t.ask("SELECT text, url FROM links"), [("the plan", "https://example.org/a?b=1&c=2")])
    same(t.text("Old charset"), "Fünf €")
    same(t.text("Nothing"), "")
    number = t.one("SELECT id FROM mails WHERE subject='Photos'")
    same(t.ask("SELECT name, type FROM files WHERE mail=?", number), [("Lake.jpg", "image/jpeg"), ("Übersicht, Teil 1.pdf", "application/pdf")])
    same(t.drive("file", number, 0, "file", number, 1, "file", number, 1)[1:], ["file 0", "file 0"])
    for (path, size), data in zip(t.ask("SELECT path, size FROM files WHERE mail=?", number), (picture, paper)):
        same(((t.folder / path).read_bytes() == data, size), (True, len(data)))
    assert "33%" in t.said or "%" in t.said
    same(t.flags(), [False, False, False, True, False, False])  # Looking at one here doesn't mark it there. The screens do.


def changes(t):
    t.put(letter("News", "Just in"))
    same(t.drive("sync", 0, "sync", 0), ["arrived 1 sync 0", "arrived 0 sync 0"])
    first, old = (t.one("SELECT id FROM mails WHERE subject=?", s) for s in ("First one", "Old charset"))
    # Done here while offline
    t.ask("UPDATE mails SET unread=0 WHERE id=?", first)
    t.ask("INSERT INTO ops(account, kind, item) VALUES(1, 0, ?)", first)
    t.ask("UPDATE mails SET role=3 WHERE id=?", old)
    t.ask("INSERT INTO ops(account, kind, item, target) VALUES(1, 2, ?, 3)", old)
    # And there
    t.there.select("INBOX")
    t.there.store("2", "+FLAGS", "\\Seen")
    t.there.store("6", "+FLAGS", "\\Deleted")
    t.there.expunge()
    same(t.drive("sync", 0), ["arrived 0 sync 0"])
    same(t.ask("SELECT subject, unread, role=kept FROM mails WHERE role=0 ORDER BY time"),
         [("First one", 0, 1), ("Grüße aus Köln", 0, 1), ("Photos", 1, 1), ("Newsletter", 0, 1), ("News", 1, 1)])
    same(t.ask("SELECT * FROM ops"), [])
    same(t.flags(), [True, True, False, True, False])
    same(t.flags("Archive"), [False])
    same(t.drive("sync", 3), ["arrived 0 sync 0"])
    same(t.one("SELECT subject FROM mails WHERE role=3"), "Old charset")
    # Gone for good
    t.ask("INSERT INTO ops(account, kind, item) VALUES(1, 3, ?)", t.one("SELECT id FROM mails WHERE role=3"))
    same(t.drive("ops"), ["ops 0"])
    same((t.flags("Archive"), t.ask("SELECT * FROM mails WHERE role=3")), ([], []))
    # An account that was made anew there
    t.there.close()
    t.there.select("Sent")


def long_folder(t):
    for i in range(130):
        t.put(letter(f"Number {i}", "x", "Shop <shop@example.net>"), "Junk", when=1798000000 + i)
    same(t.drive("sync", 4), ["arrived 0 sync 0"])
    same((t.one("SELECT count(*) FROM mails WHERE role=4"), t.one("SELECT more FROM folders WHERE role=4")), (50, 1))
    same(t.drive("older", 4, "older", 4), ["older 0", "older 0"])
    same((t.one("SELECT count(*), count(DISTINCT uid), min(time) FROM mails WHERE role=4"), t.one("SELECT more FROM folders WHERE role=4")), ((130, 130, 1798000000000), 0))


def sending(t):
    about = t.one("SELECT id FROM mails WHERE subject='Photos'")
    (t.folder / "phone/drafts").mkdir(exist_ok=True)
    def draft(number, how, about, to, subject, text, file=""):
        if file:    # As the service gets it from the shell
            shutil.copy(file, t.folder / f"phone/drafts/{number}")
        t.ask("INSERT INTO drafts(id, account, about, how, state, recipients, subject, text, file, time) VALUES(?,1,?,?,2,?,?,?,?,0)",
              number, about, how, to, subject, text, file)
    paper = t.folder / "Ticket für Zug.pdf"
    paper.write_bytes(b"%PDF ticket")
    draft(1, 0, 0, "Ben Okafor <ben@example.org>, c@example.net", "Größe", "Hi\n.\n..two\nÄ", str(paper))
    draft(2, 1, about, "anna@example.com", "Re: Photos", "Thanks")
    draft(3, 2, about, "ben@example.org", "Fwd: Photos", "See below")
    same(t.drive("send", 1, "send", 2, "send", 3), ["send 0"] * 3)
    same(t.ask("SELECT * FROM drafts"), [])
    (sender, people, raw), reply, forward = Smtp.got
    same((sender, people), (ME, ["ben@example.org", "c@example.net"]))
    read = lambda raw: email.message_from_bytes(raw, policy=email.policy.default)
    m = read(raw)
    same((m["subject"], m["to"], m["from"]), ("Größe", 'Ben Okafor <ben@example.org>, c@example.net', f'Alex <{ME}>'))
    same(m.get_body().get_content().replace("\r\n", "\n"), "Hi\n.\n..two\nÄ")
    same([(a.get_filename(), a.get_content_type(), a.get_content()) for a in m.iter_attachments()],
         [("Ticket für Zug.pdf", "application/pdf", b"%PDF ticket")])
    m = read(reply[2])
    same(m["in-reply-to"], t.one("SELECT message FROM mails WHERE id=?", about))
    text = m.get_body().get_content().replace("\r\n", "\n")
    assert text.startswith("Thanks\n\nAnna Berg <anna@example.com>, 2026-") and text.endswith(":\n> Look\n"), text
    m = read(forward[2])
    same([a.get_filename() for a in m.iter_attachments()], ["Lake.jpg", "Übersicht, Teil 1.pdf"])
    same(t.flags("Sent"), [True] * 3)
    same(t.drive("sync", 1), ["arrived 0 sync 0"])
    same(t.ask("SELECT name, address, subject FROM mails WHERE role=1 ORDER BY uid")[0], ("Ben Okafor", "ben@example.org", "Größe"))
    same(t.one("SELECT name FROM people WHERE address='BEN@example.org'"), "Ben Okafor")

    Smtp.refuse = "550 nobody here"
    draft(4, 0, 0, "x@example.org", "a", "b")
    same((t.drive("send", 4), t.one("SELECT state FROM drafts WHERE id=4")), (["send 0"], 4))
    Smtp.refuse = "451 later"
    t.ask("UPDATE drafts SET state=2")
    same((t.drive("send", 4), t.one("SELECT state FROM drafts WHERE id=4")), (["send 1"], 2))
    Smtp.refuse, Smtp.silent = None, True
    same((t.drive("send", 4), t.one("SELECT state FROM drafts WHERE id=4")), (["send 0"], 4))
    Smtp.silent = False
    t.ask("UPDATE drafts SET state=2")
    same((t.drive("send", 4), t.ask("SELECT state FROM drafts")), (["send 0"], []))
    a, b = (read(raw)["message-id"] for _, _, raw in Smtp.got[-2:])
    same(a, b)  # Whoever got both sees one.

    # An address that a server could take for more than one, or for a command of its own
    sent = len(Smtp.got)
    for odd in ("ben@example.org\r\nDATA", "ben@example.org\n", "Ben <ben x@example.org>", "c@example.net, ben", ";@example.org;x@example.org", ","):
        draft(4, 0, 0, odd, "a", "b")
        same((t.drive("send", 4), t.one("SELECT state FROM drafts WHERE id=4"), len(Smtp.got)), (["send 0"], 4, sent))
        t.ask("DELETE FROM drafts")

    # Every file of a mail is passed on, with one of the owner's own.
    many = [(f"{i}.png", "image/png", os.urandom(30_000 + i)) for i in range(7)]
    t.put(letter("Many", "Seven", files=many))
    same(t.drive("sync", 0), ["arrived 1 sync 0"])
    about = t.one("SELECT id FROM mails WHERE subject='Many'")
    draft(5, 2, about, "ben@example.org", "Fwd: Many", "All", str(paper))
    same((t.drive("send", 5), t.ask("SELECT state FROM drafts")), (["send 0"], []))
    got = [(a.get_filename(), a.get_content()) for a in read(Smtp.got[-1][2]).iter_attachments()]
    same([name for name, _ in got], ["Ticket für Zug.pdf"] + [name for name, _, _ in many])
    assert [data for _, data in got[1:]] == [data for _, _, data in many]
    # As large as it gets. The phone gives the service 64 MB, where the file itself doesn't count:
    # it is read from the flash and can leave the memory at any time.
    paper.write_bytes(os.urandom(1 << 20) * 24)
    draft(6, 0, 0, "ben@example.org", "Large", "Here", str(paper))
    same((t.drive("send", 6), t.ask("SELECT state FROM drafts")), (["send 0"], []))
    assert next(read(Smtp.got.pop()[2]).iter_attachments()).get_content() == paper.read_bytes()
    assert t.peak - 24 < 32 or SANITIZE, t.peak
    # Too much for one mail is said, and nothing of it is sent.
    paper.write_bytes(bytes(23 << 20))
    (t.folder / t.one("SELECT path FROM files WHERE mail=? AND n=0", about)).write_bytes(bytes(2 << 20))
    sent = len(Smtp.got)
    draft(6, 2, about, "ben@example.org", "Fwd: Many", "All", str(paper))
    same((t.drive("send", 6), t.one("SELECT state FROM drafts WHERE id=6"), len(Smtp.got)), (["send 0"], 4, sent))
    t.ask("DELETE FROM drafts")


def signing(t):
    same(t.drive("try"), ["try 0"])
    same(t.drive("secret", 1, "wrong", "account", 1, "try", "sync", 0), ["secret 0", "account 0", "try 2", "arrived 0 sync 2"])
    same(t.drive("secret", 1, PASSWORD, "account", 1, "try"), ["secret 0", "account 0", "try 0"])
    same(oct((t.folder / "phone/keys/1").stat().st_mode & 0o777), "0o600")
    t.ask("UPDATE accounts SET imap='localhost:1', smtp='localhost:1'")
    same(t.drive("sync", 0), ["arrived 0 sync 1"])
    t.ask("UPDATE accounts SET imap=?", f"127.0.0.1:{t.imap}")  # The name in the certificate is another.
    same(t.drive("sync", 0), ["arrived 0 sync 3"])
    t.ask("UPDATE accounts SET imap=?, smtp=?", f"localhost:{t.imap}", f"localhost:{t.smtp}")


def other_server(t):
    """Everything numbered anew, and without MOVE or UIDPLUS."""
    t.start(move=False)
    t.put(letter("Anew", "Here"))
    t.put(letter("Away", "There"))
    same(t.drive("sync", 0), ["arrived 0 sync 0"])
    same([s for s, in t.ask("SELECT subject FROM mails WHERE role=0 ORDER BY uid")], ["Anew", "Away"])
    t.ask("INSERT INTO ops(account, kind, item, target) SELECT 1, 2, id, 5 FROM mails WHERE subject='Away'")
    same(t.drive("sync", 0, "sync", 5), ["arrived 0 sync 0", "arrived 0 sync 0"])
    same(t.ask("SELECT subject, role FROM mails WHERE role IN (0, 5) ORDER BY uid, role"), [("Anew", 0), ("Away", 5)])


def calendars(t):
    there = t.calendars
    monday = date.today() + timedelta(days=7 - date.today().weekday())
    day = lambda n, form="%Y%m%d": (monday + timedelta(days=n)).strftime(form)
    number = lambda n: (monday + timedelta(days=n)).toordinal() + 305  # As in native/when.h
    def berlin(n, hour):  # The moment that it's this late there
        for summer in (2, 1):
            at = datetime.combine(monday + timedelta(days=n), datetime.min.time(), timezone.utc) + timedelta(hours=hour - summer)
            ends = [max(date(at.year, m, d) for d in range(25, 32) if date(at.year, m, d).weekday() == 6) for m in (3, 10)]
            if (summer == 2) == (datetime(*ends[0].timetuple()[:3], 1, tzinfo=timezone.utc) <= at < datetime(*ends[1].timetuple()[:3], 1, tzinfo=timezone.utc)):
                return int(at.timestamp())
    local = lambda name, n, hour: f"{name};TZID=Europe/Berlin:{day(n)}T{hour:02d}0000"
    agenda = lambda first, last: [line.split("|")[1:] for line in t.drive("agenda", number(first), number(last))[:-1]]
    event = lambda n, hour, hours, kind, remind, title, place="": \
        [f"{number(n)}-{number(n)}", str(berlin(n, hour)), str(berlin(n, hour + hours)), kind, str(remind), title, place]

    there.put("a.ics", "UID:a", local("DTSTART", 0, 9), local("DTEND", 0, 10), "RRULE:FREQ=WEEKLY", "SUMMARY:Team", "LOCATION:Room 2",
              "BEGIN:VALARM", "ACTION:DISPLAY", "DESCRIPTION:x", "TRIGGER:-PT10M", "END:VALARM",
              inside=[("UID:a", local("RECURRENCE-ID", 7, 9), local("DTSTART", 8, 11), local("DTEND", 8, 12), "SUMMARY:Team later")])
    there.put("b.ics", "UID:b", f"DTSTART;VALUE=DATE:{day(2)}", f"DTEND;VALUE=DATE:{day(5)}", "SUMMARY:Trip & more")
    there.put("c%20d.ics", "UID:c", local("DTSTART", 1, 14), local("DTEND", 1, 15), "SUMMARY:Lunch", "DESCRIPTION:Keep")
    there.put("old.ics", "UID:old", "DTSTART:20200101T100000Z", "DTEND:20200101T110000Z", "SUMMARY:Long ago")
    same(t.drive("calendars"), ["calendars 0"])  # None is known for this account.
    t.ask("UPDATE accounts SET dav=?", f"https://localhost:{there.port}/")
    same(t.drive("calendars"), ["calendars 0"])
    same(t.ask("SELECT name, writable, shown, remote FROM calendars"), [("Home & work", 1, 1, there.url.replace("@", "%40"))])
    same(t.ask("SELECT count(*) FROM series"), [(3,)])
    week = [["%d-%d" % (number(2), number(4)), str(berlin(2, 0)), str(berlin(5, 0)), "101", "-1", "Trip & more", ""],
            event(0, 9, 1, "011", 10, "Team", "Room 2"), event(1, 14, 1, "001", -1, "Lunch")]
    same(agenda(0, 6), week)
    same(agenda(3, 3), week[:1])
    same(agenda(7, 13), [event(8, 11, 1, "011", -1, "Team later")])
    same(agenda(91, 91), [event(91, 9, 1, "011", 10, "Team", "Room 2")])
    said = t.drive("reminder", berlin(0, 9) - 601, "reminder", berlin(0, 9) - 600)
    same((said[0].split()[0], said[2].split()[0]), (str(berlin(0, 9) - 600), str(berlin(14, 9) - 600)))

    # Nothing new, then a change there. Each event keeps its number.
    log = t.folder / "radicale.log"
    before, numbers = log.read_text().count("REPORT request"), t.ask("SELECT id, which FROM events ORDER BY id")
    same(t.drive("calendars"), ["calendars 0"])
    same(log.read_text().count("REPORT request"), before)
    there.put("a.ics", "UID:a", local("DTSTART", 0, 9), local("DTEND", 0, 10), "RRULE:FREQ=WEEKLY", "SUMMARY:Team 2")
    there.do("DELETE", there.url + "b.ics")
    same(t.drive("calendars"), ["calendars 0"])
    same(agenda(0, 13), [event(0, 9, 1, "011", -1, "Team 2"), event(1, 14, 1, "001", -1, "Lunch"), event(7, 9, 1, "011", -1, "Team 2")])
    kept = t.ask("SELECT id, which FROM events ORDER BY id")
    same(len(set(numbers) - set(kept)), 1)  # Only the trip is gone.

    # Made here: seen at once, there after the next sync
    main = t.one("SELECT id FROM calendars")
    lunch, team = (t.one("SELECT id FROM events WHERE title=? ORDER BY start LIMIT 1", title) for title in ("Lunch", "Team 2"))
    same(t.drive("save", 0, main, berlin(3, 18), berlin(3, 19), 0, 2, 30, "Yoga, slow", "save", 0, main, number(4), number(5), 1, 0, -1, "Fair",
                 "save", lunch, main, berlin(1, 13), berlin(1, 14), 0, 0, 60, "Lunch", "remove", team), ["save 0", "save 0", "save 0", "remove 0"])
    week = [["%d-%d" % (number(4), number(5)), str(berlin(4, 0)), str(berlin(6, 0)), "101", "-1", "Fair", ""],
            event(1, 13, 1, "001", 60, "Lunch"), event(3, 18, 1, "011", 30, "Yoga, slow")]
    same(agenda(0, 6), week)
    same(len(there.all()), 3)
    same(t.drive("calendars"), ["calendars 0"])
    same(t.ask("SELECT * FROM ops"), [])
    same(agenda(0, 6), week)
    texts = {text.split("SUMMARY:")[1].split("\n")[0]: text for text in there.all()}
    assert f"DTSTART;TZID=Europe/Berlin:{day(3)}T180000" in texts["Yoga\\, slow"] and "RRULE:FREQ=WEEKLY" in texts["Yoga\\, slow"]
    assert f"DTSTART;VALUE=DATE:{day(4)}\n" in texts["Fair"] and f"DTEND;VALUE=DATE:{day(6)}\n" in texts["Fair"]
    assert f"DTSTART;TZID=Europe/Berlin:{day(1)}T130000" in texts["Lunch"] and "DESCRIPTION:Keep" in texts["Lunch"]
    assert f"EXDATE;TZID=Europe/Berlin:{day(0)}T090000" in texts["Team 2"]
    # Made and changed before it left, and one that is removed altogether
    same(t.drive("save", 0, main, berlin(5, 8), berlin(5, 9), 0, 0, -1, "Early"), ["save 0"])
    early = t.one("SELECT id FROM events WHERE title='Early'")
    same(t.drive("save", early, main, berlin(5, 10), berlin(5, 11), 0, 0, -1, "Late", "remove", lunch, "calendars"), ["save 0", "remove 0", "calendars 0"])
    same(agenda(0, 6), [week[0], week[2], event(5, 10, 1, "001", -1, "Late")])
    assert not any("Lunch" in text or "Early" in text for text in there.all())
    # Changed in both places: the one there wins if it was sooner, and the other is said no to only while nobody has read it.
    there.put("x.ics", "UID:x", local("DTSTART", 6, 9), local("DTEND", 6, 10), "SUMMARY:Gone there")
    same(t.drive("calendars"), ["calendars 0"])
    gone = t.one("SELECT id FROM events WHERE title='Gone there'")
    there.do("DELETE", there.url + "x.ics")
    same(t.drive("save", gone, main, berlin(6, 10), berlin(6, 11), 0, 0, -1, "Changed here", "calendars"), ["save 0", "calendars 0"])
    same(t.ask("SELECT * FROM events WHERE title IN ('Gone there', 'Changed here')"), [])

    # A new one that is changed while it's on its way there
    same(t.drive("save", 0, main, berlin(6, 12), berlin(6, 13), 0, 0, -1, "One"), ["save 0"])
    t.ask("""CREATE TRIGGER meanwhile BEFORE UPDATE OF source ON series WHEN new.source='' AND old.source LIKE '%SUMMARY:One%' BEGIN
             UPDATE series SET source=replace(source, 'SUMMARY:One', 'SUMMARY:Two') WHERE id=old.id; SELECT RAISE(IGNORE); END""")
    same(t.drive("calendars"), ["calendars 0"])
    t.ask("DROP TRIGGER meanwhile")
    same(agenda(6, 6), [event(6, 12, 1, "001", -1, "Two")])
    same(t.drive("remove", t.one("SELECT id FROM events WHERE title='Two'"), "calendars"), ["remove 0", "calendars 0"])

    # Changed here while the one there is on its way: it stays, and goes there the next time.
    there.put("y.ics", "UID:y", local("DTSTART", 6, 9), local("DTEND", 6, 10), "SUMMARY:First")
    same(t.drive("calendars"), ["calendars 0"])
    there.put("y.ics", "UID:y", local("DTSTART", 6, 9), local("DTEND", 6, 10), "SUMMARY:Theirs")
    t.ask("""CREATE TRIGGER meanwhile AFTER UPDATE OF name ON calendars BEGIN UPDATE events SET title='Mine' WHERE title='First';
             INSERT INTO ops(account, kind, item) SELECT 1, 4, id FROM series WHERE uid='y'; END""")
    same(t.drive("calendars"), ["calendars 0"])
    t.ask("DROP TRIGGER meanwhile")
    same(agenda(6, 6), [event(6, 9, 1, "001", -1, "Mine")])
    same(t.drive("calendars"), ["calendars 0"])
    same((agenda(6, 6), t.ask("SELECT * FROM ops"), sum("SUMMARY:Mine" in text for text in there.all())), ([event(6, 9, 1, "001", -1, "Mine")], [], 1))
    there.do("DELETE", there.url + "y.ics")
    same(t.drive("calendars"), ["calendars 0"])

    # Switched off and on, and a wrong password
    t.ask("UPDATE calendars SET shown=0")
    same(agenda(0, 6), [])
    t.ask("UPDATE calendars SET shown=1")
    same(t.drive("secret", 1, "wrong", "account", 1, "calendars", "secret", 1, PASSWORD, "account", 1, "calendars")[2::3], ["calendars 2", "calendars 0"])
    t.week = (day, berlin, agenda, number)


def invitations(t):
    day, berlin, agenda, number = t.week
    def invite(uid, title, method="REQUEST", by="anna@example.com"):
        m = EmailMessage(policy=email.policy.SMTP)
        m["Subject"], m["From"], m["To"], m["Message-ID"] = title, "Anna Berg <anna@example.com>", ME, f"<{uid}-{method}@example.com>"
        m.set_content("You are invited")
        event = ["BEGIN:VCALENDAR", "VERSION:2.0", "PRODID:x", f"METHOD:{method}", *BERLIN.split("\r\n")[:-1], "BEGIN:VEVENT", "DTSTAMP:20270101T000000Z", *lines(uid, title, by), "END:VEVENT", "END:VCALENDAR", ""]
        m.add_alternative("\r\n".join(event).encode(), "text", "calendar", params={"method": method, "charset": "utf-8"})
        m.add_attachment("\r\n".join(event).encode(), maintype="application", subtype="ics", filename="invite.ics")
        return m.as_bytes()
    lines = lambda uid, title, by="anna@example.com": [f"UID:{uid}", f"DTSTART;TZID=Europe/Berlin:{day(2)}T150000", f"DTEND;TZID=Europe/Berlin:{day(2)}T160000", f"SUMMARY:{title}",
                                f"ORGANIZER;CN=Anna:mailto:{by}", f"ATTENDEE;PARTSTAT=NEEDS-ACTION;RSVP=TRUE:mailto:{ME}", "ATTENDEE;PARTSTAT=ACCEPTED:mailto:ben@example.org"]
    there = t.calendars
    t.put(invite("one", "In the calendar"))
    there.put("one.ics", *lines("one", "In the calendar"))
    t.put(invite("two", "Only a mail"))
    same(t.drive("sync", 0), ["arrived 0 sync 0"])
    one, two = (t.one("SELECT id FROM mails WHERE subject=?", s) for s in ("In the calendar", "Only a mail"))
    same((t.text("In the calendar"), t.text("Only a mail")), ("You are invited",) * 2)
    same(t.ask("SELECT uid, title, start, reply, organiser FROM invites ORDER BY uid"),
         [("one", "In the calendar", berlin(2, 15), 0, "anna@example.com"), ("two", "Only a mail", berlin(2, 15), 0, "anna@example.com")])
    same(t.ask("SELECT count(*) FROM files WHERE mail IN (?, ?)", one, two), [(0,)])
    Smtp.got.clear()
    same(t.drive("answer", one, 1, "Yes: In the calendar", "answer", two, 3, "No: Only a mail", "calendars"), ["answer 0", "answer 0", "calendars 0"])
    same(t.ask("SELECT uid, reply FROM invites ORDER BY uid"), [("one", 1), ("two", 3)])
    same(t.ask("SELECT uid, reply FROM series WHERE uid IN ('one', 'two')"), [("one", 1)])
    text = [text for text in there.all() if "UID:one" in text][0]
    assert f"PARTSTAT=ACCEPTED:mailto:{ME}" in text and "RSVP" not in text, text
    same(t.drive("send", t.one("SELECT id FROM drafts")), ["send 0"])
    (_, people, raw), = Smtp.got
    m = email.message_from_bytes(raw, policy=email.policy.default)
    parts = [p for p in m.walk() if p.get_content_type() == "text/calendar"]
    same((people, m["subject"], parts[0].get_param("method")), (["anna@example.com"], "No: Only a mail", "REPLY"))
    answer = parts[0].get_content()
    assert "METHOD:REPLY" in answer and f"PARTSTAT=DECLINED:mailto:{ME}" in answer.replace("\r\n ", "").replace("\n ", "") and "ben@" not in answer, answer
    t.put(invite("two", "Only a mail", "CANCEL"))
    same(t.drive("sync", 0), ["arrived 1 sync 0"])
    number = t.one("SELECT max(id) FROM mails")
    same(t.drive("text", number), ["text 0"])
    same(t.one("SELECT cancelled FROM invites WHERE mail=?", number), 1)
    # An invitation that wants its answer sent to others too gets none.
    for by in ("anna@example.com,ben@example.org", "anna@example.com ben@example.org", "nobody"):
        t.put(invite("more", "For two", by=by))
        same(t.drive("sync", 0), ["arrived 1 sync 0"])
        number = t.one("SELECT max(id) FROM mails")
        same(t.drive("text", number, "answer", number, 1, "Yes", "calendars"), ["text 0", "answer 0", "calendars 0"])
        same((t.ask("SELECT * FROM drafts"), t.ask("SELECT * FROM ops")), ([], []))


def service(t):
    """The service as the bus starts it, and the shell's half against it."""
    t.ask("DELETE FROM accounts")
    (t.folder / "phone/keys/1").unlink()
    (t.folder / "services").mkdir()
    (t.folder / "services/org.openflip.Mail1.service").write_text(f"[D-BUS Service]\nName=org.openflip.Mail1\nExec={t.folder.parent}/service\n")
    (t.folder / "bus.conf").write_text(f"""<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-BUS Bus Configuration 1.0//EN"
        "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd"><busconfig><type>custom</type><listen>unix:path={t.folder}/bus</listen>
        <servicedir>{t.folder}/services</servicedir><policy context="default"><allow own="*"/><allow send_destination="*"/><allow receive_sender="*"/></policy></busconfig>""")
    env = dict(t.env, DBUS_SYSTEM_BUS_ADDRESS=f"unix:path={t.folder}/bus",
               OPENFLIP_MAIL_SERVERS=f"localhost:{t.imap} localhost:{t.smtp} https://localhost:{t.calendars.port}/")
    bus = subprocess.Popen(["dbus-daemon", f"--config-file={t.folder}/bus.conf", "--nofork"], env=env, cwd=t.folder, stderr=open(t.folder / "bus.log", "w"))
    while not (t.folder / "bus").exists():
        time.sleep(0.02)
    def shell(*steps):
        ran = subprocess.run([t.folder.parent / "shell", *map(str, steps)], env=env, cwd=t.folder, capture_output=True, text=True, timeout=90)
        t.said = ran.stderr
        assert not ran.returncode and "ERROR" not in ran.stderr and "runtime error" not in ran.stderr, ran.stdout + ran.stderr + (t.folder / "bus.log").read_text()
        if "DEBUG" in os.environ:
            print(ran.stdout, ran.stderr)
        return ran.stdout.rstrip("\n").split("\n")
    alive = lambda: subprocess.run(["pgrep", "-f", f"{t.folder.parent}/service"], capture_output=True).returncode == 0
    try:
        t.put(letter("Hello", "First text"))
        t.put(letter("Papers", "See file", files=[("Plan.pdf", "application/pdf", b"%PDF-1.4 x")]))
        same(shell("sign", 0, ME, "wrong", "sign", 1, ME, "x"), ["sign: 5", "sign: 9"])
        same(shell("sign", 0, ME, PASSWORD, "settle", "list", 0), ["sign: 4", "settle: 0 2", "list: Papers*, Hello*"])
        same(t.ask("SELECT name FROM calendars"), [("Home & work",)])
        # The service can be writing just when the shell looks.
        writing = sqlite3.connect(t.folder / "phone/mail.db", isolation_level=None, check_same_thread=False)
        writing.execute("BEGIN EXCLUSIVE")
        done = threading.Timer(3, writing.close)
        done.start()
        same(shell("list", 0, "open", "Hello", "list", 0), ["list: ", "open: 2 First text", "list: Papers*, Hello*"])
        done.join()
        same(shell("open", "Hello", "read", "Hello", "file", "Papers"), ["open: 2 First text", "read: ", f"file: 2 phone/files/{t.one('SELECT id FROM mails WHERE subject=?', 'Papers')}-0/Plan.pdf"])
        t.put(letter("Later", "x"))
        paper = t.folder / "only mine.pdf"
        paper.write_bytes(b"%PDF mine")
        tomorrow = int(time.time()) + 86400
        number = (datetime.now() + timedelta(days=1)).toordinal() + 305
        same(shell("check", 0, "news", "move", "Hello", 3, "send", "ben@example.org", "With paper", paper, "event", "Dentist", tomorrow, number),
             ["check: 0 2", "news: 0 1 Anna Berg: Later", "move: ", "send: ", f"event: Dentist {number}"])
        assert alive()
        for _ in range(100):
            if not alive():
                break
            time.sleep(0.1)
        assert not alive(), "It should end when it has nothing to do."
        (_, _, raw), = Smtp.got
        part, = email.message_from_bytes(raw, policy=email.policy.default).iter_attachments()
        same((part.get_filename(), part.get_content()), ("only mine.pdf", b"%PDF mine"))
        assert "SUMMARY:Dentist" in t.calendars.all()[0]
        same((t.flags("Archive"), len(t.flags())), ([True], 2))
        # A saved draft is sent with the service's copy, and the shell opens nothing that only the database names.
        Smtp.got.clear()
        number, = re.findall(r"save: (\d+)", "\n".join(shell("save", paper)))
        paper.unlink()
        same(shell("again", number), ["again: sent"])
        part, = email.message_from_bytes(Smtp.got.pop()[2], policy=email.policy.default).iter_attachments()
        same(part.get_content(), b"%PDF mine")
        paper.write_bytes(b"%PDF mine")
        number, = re.findall(r"save: (\d+)", "\n".join(shell("save", paper)))
        secret = t.folder / "not for mail"
        secret.write_text("secret")
        (t.folder / f"phone/drafts/{number}").unlink()
        t.ask("UPDATE drafts SET file=?", str(secret))
        same((shell("again", number), Smtp.got, list((t.folder / "phone/drafts").iterdir())), (["again: failed"], [], []))
        Smtp.refuse = "550 no"
        same(shell("remove", "wait", 1500), ["remove: ", "wait: done"])
        same([t.ask(f"SELECT * FROM {table}") for table in ("accounts", "mails", "events", "files")], [[]] * 4)
        left = lambda: [*(t.folder / "phone/keys").iterdir(), *(t.folder / "phone/files").iterdir()]
        for _ in range(50):     # The files go after the answer.
            if left():
                time.sleep(0.1)
        same(left(), [])
    finally:
        Smtp.refuse = None
        bus.terminate()
        bus.wait()


GROUPS = {"mails": (signing, reading, changes, long_folder, sending, other_server), "calendars": (calendars, invitations), "service": (service,)}
FORMATS = ("mime",), ("ics", "3000")


def run(folder, group):
    folder = folder / f"run-{group}"
    folder.mkdir()
    for name in ("cert.pem", "key.pem"):
        shutil.copy(folder.parent / name, folder)
    t = Test(folder)
    try:
        subprocess.run([folder.parent / "driver"], env=t.env, cwd=folder, check=True, capture_output=True)
        t.ask("INSERT INTO accounts(kind, address, name, user, imap, smtp) VALUES(2,?,?,?,?,?)", ME, "Alex", ME, f"localhost:{t.imap}", f"localhost:{t.smtp}")
        same(t.drive("secret", 1, PASSWORD), ["secret 0"])
        for step in GROUPS[group]:
            step(t)
            print(step.__name__, "ok,", f"{t.peak} MB at most" if t.peak else t.said.strip().split("\n")[-1], flush=True)
    finally:
        for server in (t.server, t.calendars.server):
            server.terminate()


def main():
    if len(sys.argv) > 2:
        return run(Path(sys.argv[1]), sys.argv[2])
    folder = Path(tempfile.mkdtemp(prefix="openflip-mail-"))
    try:
        os.chmod(folder, 0o755)
        certificate(folder)
        build(folder)
        # Each group has servers of its own, so they can run side by side.
        groups = [subprocess.Popen([sys.executable, "-B", __file__, folder, group]) for group in sys.argv[1:] or GROUPS]
        if len(sys.argv) < 2:
            formats(folder)
        if any([group.wait() for group in groups]):
            sys.exit(1)
        print("OPENFLIP_MAIL_OK")
    finally:
        if "KEEP" not in os.environ:
            shutil.rmtree(folder, ignore_errors=True)


if __name__ == "__main__":
    main()
