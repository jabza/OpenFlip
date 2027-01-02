"""Tests openflip-spotify and the shell's half of it against a made-up Spotify on this PC.

    python3 tests/spotify/spotify.py

Needs dbus-daemon and the headers of libcurl, OpenSSL and libsystemd. player.py stands
in for Spotify's player, and a few lines of Python here for its site. Everything is made
up and stays in one folder that is removed again. SANITIZE, CC, PKG_CONFIG and EMULATOR
are as in tests/mail/mail.py.
"""
import base64
import hashlib
import http.client
import io
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
from datetime import date
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, quote, urlsplit

ROOT = Path(__file__).resolve().parents[2]
CC = os.environ.get("CC", "cc")
SANITIZE = os.environ.get("SANITIZE", "-fsanitize=address,undefined -fno-sanitize-recover=undefined").split()
EMULATOR = os.environ.get("EMULATOR", "")
SLOW = 8 if EMULATOR else 1
CLIENT = "0123456789abcdef0123456789abcdef"
NEW, SIGN_IN, READY = 1, 2, 3
OFFLINE, BUSY, REFUSED, NO_PREMIUM, OLD, SILENT, FULL = range(1, 8)
NOTHING, LOADING, PLAYS, PAUSED = range(4)


def same(got, want):
    assert got == want, f"\n got {got}\nwant {want}"


class Spotify(BaseHTTPRequestHandler):
    """Its site, its Web API, its pictures and the download of the player."""
    protocol_version = "HTTP/1.1"
    asked, codes, refreshed = [], {}, 0
    access, refresh, trouble, made, collection = None, "refresh-0", None, 0, True
    premium = online = True
    saved = set()
    folder = None

    def log_message(self, *_):
        pass

    def answer(self, status, body=b"", kind="application/json", **headers):
        body = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        for name, value in headers.items():
            self.send_header(name.replace("_", "-"), value)
        self.end_headers()
        self.wfile.write(body)

    def do(self):
        me, url = Spotify, urlsplit(self.path)
        q = {name: value[0] for name, value in parse_qs(url.query).items()}
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0)).decode()
        if not me.online:
            self.close_connection = True
            return self.connection.close()
        me.asked.append((self.command, url.path, q, body))
        if url.path == "/player.tar.gz":
            return self.answer(200, player(me.made), "application/gzip") if me.made else self.answer(503)
        if url.path.startswith("/cover/"):
            return self.answer(200, b"\xff\xd8 picture", "image/jpeg")
        if url.path == "/accounts/api/token":
            form = {name: value[0] for name, value in parse_qs(body).items()}
            assert form["client_id"] == CLIENT
            if form["grant_type"] == "authorization_code":
                proof = base64.urlsafe_b64encode(hashlib.sha256(form["code_verifier"].encode()).digest()).rstrip(b"=").decode()
                if me.codes.pop(form["code"], None) != proof:
                    return self.answer(400, {"error": "invalid_grant"})
            elif form["refresh_token"] != me.refresh:
                return self.answer(400, {"error": "invalid_grant", "error_description": "Refresh token revoked"})
            me.refreshed += 1
            me.access, me.refresh = f"access-{me.refreshed}", f"refresh-{me.refreshed}"
            return self.answer(200, {"access_token": me.access, "token_type": "Bearer", "expires_in": 3600, "refresh_token": me.refresh, "scope": "x"})
        assert url.path.startswith("/v1/"), url.path
        if self.headers["Authorization"] != f"Bearer {me.access}":
            return self.answer(401, {"error": {"status": 401, "message": "The access token expired"}})
        if me.trouble:
            return self.answer(me.trouble, {"error": {"status": me.trouble, "message": "no"}}, **({"Retry_After": "2"} if me.trouble == 429 else {}))
        status, data = self.api(self.command, url.path[3:], q, body)
        self.answer(status, data)

    do_GET = do_PUT = do_POST = do_DELETE = do

    def api(self, method, path, q, body):
        me = Spotify
        at, limit = int(q.get("offset", 0)), int(q.get("limit", 20))
        artists = [{"name": "Ann", "type": "artist"}, {"name": "Bj\u00f6rn \"B\"", "type": "artist"}]
        song = lambda i, where="l": {"type": "track", "uri": f"spotify:track:{where}{i}", "name": f"Song {i}", "artists": artists, "duration_ms": 61499 + i * 1000}
        album = lambda i: {"type": "album", "uri": f"spotify:album:a{i}", "name": f"Album {i}", "artists": artists, "total_tracks": 9, "release_date": "2019-04-05"}
        lists = lambda i, owner="alex", **more: {"type": "playlist", "uri": f"spotify:playlist:p{i}", "name": f"List {i}", "owner": {"id": owner, "display_name": owner.title()},
                                                 "collaborative": False, "items": {"total": 130}, **more}
        page = lambda total, one, most=50: (200, {"total": total, "items": [one(i) for i in range(at, min(at + limit, total))]}) if limit <= most else (400, {})
        if path == "/me":
            return 200, {"id": "alex", "display_name": "Alex"}
        if path == "/me/tracks":
            return page(120, lambda i: {"added_at": "x", "track": song(i)})
        if path == "/me/playlists":
            return 200, {"total": 3, "items": [lists(0), lists(1, "spotify"), lists(2, "sam", collaborative=True)]}
        if path == "/me/albums":
            return page(2, lambda i: {"album": album(i)})
        if path == "/me/shows":
            return page(1, lambda i: {"show": {"type": "show", "uri": "spotify:show:s0", "name": "Show", "publisher": "Pub", "total_episodes": 7}})
        if path == "/me/player/recently-played":
            return 200, {"items": [{"track": song(i)} for i in (4, 5, 4)]}
        if path == "/playlists/p0/items":
            return page(130, lambda i: {"item": None if i == 1 else song(i, "p")}, 100)
        if path == "/albums/a1/tracks":
            return page(9, lambda i: song(i, "a"))
        if path == "/artists/x/albums":
            return page(23, album, 10)
        if path == "/shows/s0/episodes":
            return page(7, lambda i: {"type": "episode", "uri": f"spotify:episode:e{i}", "name": f"Episode {i}", "duration_ms": 1800000, "release_date": "2026-12-30"})
        if path == "/search":
            assert limit <= 10 and "%" not in q["q"]
            if q["q"] == "nothing":
                return 200, {name + "s": {"items": [], "total": 0} for name in q["type"].split(",")}
            if q["type"] == "track":
                return 200, {"tracks": page(900, song)[1]}
            return 200, {"best_match": {"items": [album(3)]}, "tracks": {"items": [song(i) for i in range(3)], "total": 3}, "albums": {"items": [album(3), album(4), album(5)], "total": 3},
                         "artists": {"items": [{"type": "artist", "uri": f"spotify:artist:{i}", "name": f"Ann {i}"} for i in "xyz"], "total": 3},
                         "playlists": {"items": [None, lists(1, "spotify"), lists(2, "sam")], "total": 3},
                         "shows": {"items": [{"type": "show", "uri": "spotify:show:s0", "name": "\U0001f399\ufe0f \u05e9\u05dc\u05d5\u05dd \u6771\u4eac " * 9, "publisher": None, "total_episodes": 7}], "total": 1}}
        if path == "/me/library/contains":
            return 200, [uri in me.saved for uri in q["uris"].split(",")]
        if path == "/me/library":
            (me.saved.add if method == "PUT" else me.saved.discard)(q["uris"])
            return 200, b""
        if path == "/me/player/devices":
            return 200, {"devices": [{"id": "bad id", "name": "OpenFlip"}, {"id": "other1", "name": "Kitchen", "is_active": True}, {"id": "abc123", "name": "OpenFlip", "is_active": False}]}
        if path == "/me/player/queue":
            remote(command="add_to_queue", uri=q["uri"])
            return 204, b""
        if path == "/me/player/play":
            assert method == "PUT" and q["device_id"] == "abc123"
            if not me.premium:
                return 403, {"error": {"status": 403, "message": "Player command failed: Premium required", "reason": "PREMIUM_REQUIRED"}}
            want = json.loads(body)
            if "collection" in want.get("context_uri", "") and not me.collection:
                return 400, {"error": {"status": 400, "message": "Can't have offset for context type"}}
            kind = "l" if "collection" in want.get("context_uri", "") else "p"
            songs = want.get("uris") or [f"spotify:track:{kind}{i}" for i in range(120)]
            remote(command="context", context="spotify:playlist:p0" if kind == "p" and "uris" not in want else None, songs=songs, at=want.get("offset", {}).get("position", 0))
            return 204, b""
        return 404, {"error": {"status": 404, "message": path}}


def player(made):
    """The archive that Spotify offers, with player.py in it."""
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode="w:gz") as tar:
        for name, text, mode in (("CHANGELOG.md", "x", 0o644), ("THIRD_PARTY_LICENSES.txt", "x", 0o644),
                                 ("soloist", (ROOT / "tests/spotify/player.py").read_text().replace("MADE = 0", f"MADE = {made}"), 0o555)):
            info = tarfile.TarInfo(name)
            info.size, info.mode = len(text.encode()), mode
            tar.addfile(info, io.BytesIO(text.encode()))
    return out.getvalue()


def remote(**what):
    """Something that Spotify tells the player."""
    with (Spotify.folder / "phone/soloist/remote").open("a") as file:
        file.write(json.dumps(what) + "\n")


def said(name):
    """What the player was told, of one kind."""
    lines = (Spotify.folder / "phone/soloist/log").read_text().splitlines()
    return [c for c in (json.loads(line) for line in lines if line.startswith("{")) if c["command"] == name]


def build(folder, port):
    flags = subprocess.check_output([os.environ.get("PKG_CONFIG", "pkg-config"), "--cflags", "--libs", "libcurl", "libcrypto", "libsystemd"], text=True).split()
    here = f"http://127.0.0.1:{port}"
    words = {"SPOTIFY_FOLDER": f"{folder}/phone", "SPOTIFY_API": f"{here}/v1", "SPOTIFY_ACCOUNTS": f"{here}/accounts", "SPOTIFY_PLAYER": f"{here}/player.tar.gz",
             "SPOTIFY_COVERS": f"{here}/cover/", "SPOTIFY_WIFI": "lo"}
    defines = [*(f'-D{name}="{value}"' for name, value in words.items()), f"-DSPOTIFY_REST={1500 * SLOW}", f"-DSPOTIFY_IDLE={1000 * SLOW}", f"-DSPOTIFY_WISH={4000 * SLOW}"]
    native = ROOT / "native"
    for name, files in (("service", [*(native / "spotify" / f"{one}.c" for one in ("build", "json", "library", "net", "player", "service", "setup", "web"))]),
                        ("shell", [ROOT / "tests/spotify/shell.c", native / "spotify/link.c", native / "spotify/json.c", native / "when.c", native / "lang.c", native / "lang-words.c"])):
        subprocess.run([CC, "-std=c11", "-Wall", "-Wextra", "-Werror", "-O1", "-g", *SANITIZE, "-D_TIME_BITS=64", "-D_FILE_OFFSET_BITS=64", *defines,
                        f"-I{native}", f"-I{native}/spotify", *files, *flags, "-o", folder / name], check=True)
        if EMULATOR:
            (folder / name).rename(folder / f"{name}.there")
            (folder / name).write_text(f'#!/bin/sh\nexec {EMULATOR} {folder / name}.there "$@"\n')
            (folder / name).chmod(0o755)


class Shell:
    def __init__(self, folder, env):
        self.program = subprocess.Popen([folder / "shell"], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)

    def tell(self, *words):
        self.program.stdin.write("\t".join(map(str, words)) + "\n")

    def ask(self, *words):
        self.tell(*words)
        return json.loads(self.program.stdout.readline())

    def until(self, why, seconds=8, ask=("state",)):
        end = time.time() + seconds * SLOW
        while time.time() < end:
            now = self.ask(*ask)
            if why(now):
                return now
            time.sleep(0.03)
        raise AssertionError(f"Waited in vain: {now}")

    def count(self, name):
        return self.until(lambda c: c["count"] >= 0 or c["trouble"], ask=("count", name))

    def row(self, name, i):
        return self.until(lambda r: r, ask=("row", name, i))

    def rows(self, name):
        return [self.row(name, i) for i in range(self.count(name)["count"])]


def browser(address, path, form=None):
    c = http.client.HTTPConnection(address, timeout=20)
    c.request("POST" if form else "GET", path, form, {"Content-Type": "application/x-www-form-urlencoded"} if form else {})
    answer = c.getresponse()
    return answer.status, answer.read().decode(), answer.getheader("Location")


def setting_up(t, shell):
    shell.tell("open", 1)
    same(shell.until(lambda s: s["account"])["account"], NEW)
    shell.tell("setup", 1)
    s = shell.until(lambda s: s["wifi"] and s["address"])
    same((s["done"], s["joined"], s["device"], len(s["code"])), ([0, 0, 0, 0], 0, "OpenFlip", 6))
    at, code = s["address"], "/" + s["code"]
    # Without the code there's nothing, and who guesses changes it.
    same((browser(at, "/")[0], browser(at, "/123")[0], browser(at, code + "9")[0], browser(at, "/?c=123456")[2]), (200, 403, 403, "/123456"))
    for _ in range(3):
        browser(at, "/000000", "0=right-key-123")
    s = shell.until(lambda s: "/" + s["code"] != code)
    code = "/" + s["code"]
    same(s["done"], [0, 0, 0, 0])
    assert "Soloist API Key" in browser(at, code)[1]
    assert shell.until(lambda s: s["joined"])
    # The player isn't there yet when the key comes: the download failed.
    same(shell.until(lambda s: s["setup_trouble"])["setup_trouble"], REFUSED)
    Spotify.made = int(time.time()) - 70 * 86400
    same(browser(at, code, "0=short")[2], code)
    assert "look like a key" in browser(at, code)[1]
    browser(at, code, "0=wrong-key-123%0D%0A")
    assert "look like a key" not in browser(at, code)[1]
    # The player doesn't take that one.
    browser(at, code, "1=" + CLIENT[:-1])
    assert "32 letters" in browser(at, code)[1]
    shell.until(lambda s: s["done"][0])
    shell.until(lambda s: not s["done"][0], 20)
    assert "start with this key" in browser(at, code)[1]
    browser(at, code, "0=+right-key-123+")
    shell.until(lambda s: s["done"][0])
    browser(at, code, "1=" + CLIENT)
    page = browser(at, code)[1]
    assert "right-key" not in page and CLIENT in page
    link = re.search(r"href='([^']*authorize[^']*)'", page)[1].replace("&amp;", "&")
    q = {name: value[0] for name, value in parse_qs(urlsplit(link).query).items()}
    same((q["redirect_uri"], q["code_challenge_method"], q["client_id"], "user-library-read" in q["scope"].split()), ("http://127.0.0.1:8888/openflip", "S256", CLIENT, True))
    Spotify.codes = {"wrong_proof": "x", "c-o_d.e~1": q["code_challenge"]}
    back = lambda code, state: quote(f"http://127.0.0.1:8888/openflip?code={code}&state={state}", safe="")
    browser(at, code, "2=" + back("c-o_d.e~1", "forged"))
    assert "address of the last page" in browser(at, code)[1]
    browser(at, code, "2=" + quote(f"http://127.0.0.1:8888/openflip?error=access_denied&state={q['state']}", safe=""))
    assert "agree" in browser(at, code)[1]
    browser(at, code, "2=" + back("wrong_proof", q["state"]))
    same(shell.until(lambda s: s["setup_trouble"])["setup_trouble"], REFUSED)
    browser(at, code, "2=" + back("c-o_d.e~1", q["state"]))
    shell.until(lambda s: s["done"] == [1, 1, 1, 0] and not s["setup_trouble"])
    assert "Choose this phone" in browser(at, code)[1]
    same(browser(at, code + "/now")[1].split(".")[0], "1110")
    remote(command="login")
    shell.until(lambda s: s["account"] == READY)
    assert "ready" in browser(at, code)[1]
    shell.tell("setup", 0)
    shell.until(lambda s: not s["address"])
    try:
        browser(at, code)
        raise AssertionError("The page is still there.")
    except ConnectionRefusedError:
        pass
    for name in ("account", "soloist/key"):
        same((t / "phone" / name).stat().st_mode & 0o077, 0 if name == "account" else (t / "phone" / name).stat().st_mode & 0o077)
    assert not (t / "phone/player.tar.gz").exists() and not (t / "phone/player.new").exists()


def lists(t, shell):
    liked = shell.count("liked")
    same((liked, shell.row("liked", 119)["uri"]), ({"count": 120, "trouble": 0}, "spotify:track:l119"))
    same(shell.row("liked", 0), {"uri": "spotify:track:l0", "name": "Song 0", "by": "Ann, Bj\u00f6rn \"B\"", "kind": 0, "closed": 0, "length": 61, "day": 0})
    same([(p["name"], p["by"], p["kind"], p["closed"], p["length"]) for p in shell.rows("playlists")],
         [("List 0", "Alex", 3, 0, 130), ("List 1", "Spotify", 3, 1, 130), ("List 2", "Sam", 3, 0, 130)])
    # What isn't there any more keeps its place.
    same([shell.row("spotify:playlist:p0", i)["uri"] for i in (0, 1, 2, 51)], ["spotify:track:p0", "", "spotify:track:p2", "spotify:track:p51"])
    same([a["uri"] for a in shell.rows("albums")], ["spotify:album:a0", "spotify:album:a1"])
    same([(s["name"], s["by"], s["length"]) for s in shell.rows("shows")], [("Show", "Pub", 7)])
    same([s["name"] for s in shell.rows("recent")], ["Song 4", "Song 5"])
    same(len(shell.rows("spotify:album:a1")), 9)
    albums = shell.rows("spotify:artist:x")
    same((len(albums), albums[22]["name"], albums[22]["by"]), (23, "Album 22", "2019"))
    episode = shell.rows("spotify:show:s0")[6]
    same((episode["kind"], episode["length"], episode["day"]), (1, 1800, date(2026, 12, 30).toordinal() + 305))
    show = ("\U0001f399\ufe0f \u05e9\u05dc\u05d5\u05dd \u6771\u4eac " * 9).encode()[:95].decode(errors="ignore")
    asked = len(Spotify.asked)
    found = shell.rows('find caf\u00e9 & "more" 100%?'.replace("%", ""))
    same([(f["name"], f["kind"]) for f in found], [("Album 3", 2), ("Song 0", 0), ("Song 1", 0), ("Song 2", 0), ("Ann x", 4), ("Ann y", 4),
                                                       ("Album 4", 2), ("Album 5", 2), ("List 1", 3), ("List 2", 3), (show, 5)])
    same([path for _, path, _, _ in Spotify.asked[asked:]], ["/v1/search"])  # Once for all of them
    same((shell.count("find-song x")["count"], shell.row("find-song x", 15)["name"]), (200, "Song 15"))
    same(shell.count("find nothing"), {"count": 0, "trouble": 0})
    same(shell.count("spotify:playlist:p9")["trouble"], REFUSED)
    same(shell.count("spotify:playlist:../me")["trouble"], REFUSED)
    Spotify.trouble = 429
    same(shell.count("find-album x")["trouble"], BUSY)
    Spotify.trouble = None
    asked = len(Spotify.asked)
    shell.tell("again", "find-album x")     # Not before Spotify allows it again
    same((shell.count("find-album x")["trouble"], len(Spotify.asked)), (BUSY, asked))
    time.sleep(2.1)
    shell.tell("again", "find nothing")
    same(shell.count("find nothing")["trouble"], 0)
    Spotify.access = "another"              # An hour later
    before = Spotify.refreshed
    shell.tell("again", "liked")
    same((shell.count("liked")["count"], Spotify.refreshed), (120, before + 1))
    Spotify.online = False
    shell.tell("again", "albums")
    same(shell.count("albums")["trouble"], OFFLINE)
    Spotify.online = True


def playing(t, shell):
    shell.tell("play", "", "spotify:track:one")
    same(shell.ask("state")["item"]["name"], "Picked")      # At once, before anybody answered
    s = shell.until(lambda s: s["state"] == PLAYS)
    same((s["item"], s["album"], s["album_uri"], s["artist_uri"], s["from"]),
         ({"uri": "spotify:track:one", "name": "My Song one", "by": "Ann, Bj\u00f6rn", "kind": 0, "closed": 0, "length": 60, "day": 0}, "Album of one", "spotify:album:ofone", "spotify:artist:Ann", ""))
    s = shell.until(lambda s: s["cover"])
    same(Path(s["cover"]).read_bytes(), b"\xff\xd8 picture")
    assert s["cover"].endswith("/one") and 0 <= s["position"] < 5000 * SLOW, s["position"]
    shell.tell("seek", 30000)
    assert 30000 <= shell.ask("state")["position"] < 31000
    shell.tell("pause", 1)
    s = shell.until(lambda s: s["state"] == PAUSED)
    time.sleep(0.3)
    later = shell.ask("state")["position"]
    assert 29900 <= later < 30000 + 2000 * SLOW and later == shell.ask("state")["position"], later
    shell.tell("pause", 0)
    shell.until(lambda s: s["state"] == PLAYS)
    # A key changes what the screen says once, however long the player takes and whatever it says meanwhile
    remote(command="slow", on=True)
    time.sleep(0.3)
    shell.ask("seen")
    for pause in (1, 0):
        shell.tell("pause", pause)
        time.sleep(1.2)
        same(shell.ask("seen"), f"{PLAYS}{PAUSED}" if pause else f"{PAUSED}{PLAYS}")
    # So does a seek, and of several presses the player hears only the last
    shell.tell("seek", 1000)
    time.sleep(1)
    shell.ask("seen")
    for to in (16000, 31000, 46000):
        shell.tell("seek", to)
        time.sleep(0.1)
    time.sleep(1.5)
    same(shell.ask("seen"), str(PLAYS))
    assert 46000 <= shell.ask("state")["position"] < 50000
    same([c["position_ms"] // 1000 for c in said("seek")[-2:]], [1, 46])
    remote(command="slow", on=False)
    # From inside a list
    shell.tell("play", "spotify:playlist:p0", "spotify:track:p52", 52)
    s = shell.until(lambda s: s["item"]["uri"] == "spotify:track:p52" and s["state"] == PLAYS)
    same((s["from"], s["next"], s["previous"]), ("My List p0", 1, 1))
    same([n["uri"] for n in shell.rows("next")[:2]], ["spotify:track:p53", "spotify:track:p54"])
    shell.tell("skip", 1)
    shell.until(lambda s: s["item"]["uri"] == "spotify:track:p53")
    shell.until(lambda r: r and r["uri"] == "spotify:track:p54", ask=("row", "next", 0))
    shell.tell("queue", "spotify:track:extra")
    shell.until(lambda r: r and r["uri"] == "spotify:track:extra", ask=("row", "next", 0))
    shell.tell("skip", -1)
    shell.until(lambda s: s["item"]["uri"] == "spotify:track:p52")
    # Liked songs as one list, and when Spotify doesn't take that, the songs themselves
    shell.tell("play", "liked", "spotify:track:l7", 7)
    shell.until(lambda s: s["item"]["uri"] == "spotify:track:l7" and s["state"] == PLAYS)
    same(json.loads([body for _, path, _, body in Spotify.asked if path == "/v1/me/player/play"][-1]), {"context_uri": "spotify:user:alex:collection", "offset": {"position": 7}})
    Spotify.collection = False
    shell.tell("play", "liked", "spotify:track:l60", 60)
    shell.until(lambda s: s["item"]["uri"] == "spotify:track:l60" and s["state"] == PLAYS)
    shell.until(lambda r: r and r["uri"] == "spotify:track:l61", ask=("row", "next", 0))
    # A whole album, mixed
    shell.tell("shuffle", 1)
    shell.tell("play", "spotify:album:a1", "")
    s = shell.until(lambda s: s["state"] == PLAYS and s["shuffle"] and s["from"])
    same(s["from"], "My Album a1")
    for how in (1, 2, 0):
        shell.tell("repeat", how)
        time.sleep(0.2)
        same(shell.until(lambda s: s["repeat"] == how)["repeat"], how)
    uri = s["item"]["uri"]
    shell.tell("save", uri, 1)
    shell.until(lambda s: s["saved"] and uri in Spotify.saved)
    shell.tell("skip", 1)
    shell.until(lambda s: not s["saved"] and s["item"]["uri"] != uri)
    shell.tell("skip", -1)
    shell.until(lambda s: s["saved"])
    shell.tell("save", uri, 0)
    shell.until(lambda s: not s["saved"] and uri not in Spotify.saved)
    # Somebody calls
    shell.tell("hush", 1)
    shell.until(lambda s: s["state"] == PAUSED)
    shell.tell("hush", 0)
    shell.until(lambda s: s["state"] == PLAYS)
    shell.tell("pause", 1)
    shell.until(lambda s: s["state"] == PAUSED)
    shell.tell("hush", 1)
    shell.tell("hush", 0)
    time.sleep(0.3)
    same(shell.ask("state")["state"], PAUSED)       # It was quiet before, and stays so
    shell.tell("pause", 0)
    shell.until(lambda s: s["state"] == PLAYS)
    remote(command="elsewhere")
    same(shell.until(lambda s: s["elsewhere"])["state"], PAUSED)
    shell.tell("pause", 0)
    shell.until(lambda s: not s["elsewhere"] and s["state"] == PLAYS)
    Spotify.premium = False
    shell.tell("play", "spotify:playlist:p0", "spotify:track:p3", 3)
    same(shell.until(lambda s: s["trouble"])["trouble"], NO_PREMIUM)
    Spotify.premium = True
    # It fails once, and is there again for the next song.
    remote(command="crash")
    shell.until(lambda s: s["state"] == NOTHING)
    shell.tell("play", "spotify:playlist:p0", "spotify:track:p3", 3)
    shell.until(lambda s: s["item"]["uri"] == "spotify:track:p3" and s["state"] == PLAYS)


def ending(t, shell, env):
    alive = lambda what: subprocess.run(["pgrep", "-f", str(t / what)], capture_output=True).returncode == 0
    starts = lambda: (t / "phone/soloist/log").read_text().count("start\n")
    # The tool is closed, and the music goes on.
    shell.tell("open", 0)
    time.sleep(2.5 * SLOW)
    same((shell.ask("state")["state"], alive("phone/player/soloist")), (PLAYS, True))
    # Another shell sees it too.
    other = Shell(t, env)
    other.until(lambda s: s["state"] == PLAYS and s["item"]["uri"] == "spotify:track:p3")
    other.program.stdin.close()
    other.program.wait()
    shell.tell("pause", 1)
    end = time.time() + 15 * SLOW
    while time.time() < end and (alive("phone/player/soloist") or alive("service")):
        time.sleep(0.1)
    same((alive("phone/player/soloist"), alive("service")), (False, False))
    same((shell.ask("state")["state"], shell.ask("state")["account"]), (NOTHING, READY))
    # The player is from 70 days ago, so a new one has come by itself meanwhile.
    old = int((t / "phone/player/made").read_text())
    Spotify.made = int(time.time()) - 86400
    os.utime(t / "phone/player/made", (1, 1))
    shell.tell("open", 1)
    shell.until(lambda s: s["account"] == READY)
    end = time.time() + 10 * SLOW
    while time.time() < end and int((t / "phone/player/made").read_text() if (t / "phone/player/made").exists() else old) == old:
        time.sleep(0.05)
    same(int((t / "phone/player/made").read_text()), Spotify.made)
    shell.tell("play", "", "spotify:track:two")
    shell.until(lambda s: s["state"] == PLAYS, 20)
    # One that has expired is replaced before the song plays.
    shell.tell("open", 0)
    shell.tell("pause", 1)
    end = time.time() + 15 * SLOW
    while time.time() < end and alive("service"):
        time.sleep(0.1)
    program = t / "phone/player/soloist"
    program.chmod(0o755)
    program.write_text(program.read_text().replace(f"MADE = {Spotify.made}", "MADE = 1700000001"))
    shell.tell("open", 1)
    shell.tell("play", "", "spotify:track:three")
    shell.until(lambda s: s["state"] == PLAYS and s["item"]["uri"] == "spotify:track:three", 20)
    # Six months later
    Spotify.access, Spotify.refresh = "a", "b"
    shell.tell("again", "liked")
    shell.count("liked")
    same(shell.until(lambda s: s["account"] == SIGN_IN)["account"], SIGN_IN)
    shell.tell("forget")
    shell.until(lambda s: s["account"] == NEW and s["done"] == [0, 0, 0, 0] and s["state"] == NOTHING)
    shell.tell("open", 0)
    end = time.time() + 15 * SLOW
    while time.time() < end and alive("service"):
        time.sleep(0.1)
    left = [str(p.relative_to(t / "phone")) for p in (t / "phone").rglob("*")]
    same([p for p in left if p != "covers"], [])


def main():
    folder = Path(tempfile.mkdtemp(prefix="openflip-spotify-"))
    site = ThreadingHTTPServer(("127.0.0.1", 0), Spotify)
    site.daemon_threads = True
    site.handle_error = lambda *_: None if not Spotify.online else ThreadingHTTPServer.handle_error(site, *_)
    threading.Thread(target=site.serve_forever, daemon=True).start()
    bus = shell = None
    Spotify.folder = folder
    try:
        (folder / "phone").mkdir()
        (folder / "services").mkdir()
        json_test = [CC, *SANITIZE, f"-I{ROOT}/native/spotify", ROOT / "tests/spotify/json-test.c", ROOT / "native/spotify/json.c", "-o", folder / "json"]
        subprocess.run(json_test, check=True)
        subprocess.run([*EMULATOR.split(), folder / "json"], check=True)
        build(folder, site.server_port)
        (folder / "services/org.openflip.Spotify1.service").write_text(f"[D-BUS Service]\nName=org.openflip.Spotify1\nExec={folder}/service\n")
        (folder / "bus.conf").write_text(f"""<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-BUS Bus Configuration 1.0//EN"
            "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd"><busconfig><type>custom</type><listen>unix:path={folder}/bus</listen>
            <servicedir>{folder}/services</servicedir><policy context="default"><allow own="*"/><allow send_destination="*"/><allow receive_sender="*"/></policy></busconfig>""")
        env = {name: value for name, value in os.environ.items() if "proxy" not in name.lower()}
        env.update(DBUS_SYSTEM_BUS_ADDRESS=f"unix:path={folder}/bus", COVERS=f"http://127.0.0.1:{site.server_port}/cover/", PYTHONDONTWRITEBYTECODE="1")
        bus = subprocess.Popen(["dbus-daemon", f"--config-file={folder}/bus.conf", "--nofork"], env=env, cwd=folder, stdout=subprocess.DEVNULL, stderr=(folder / "bus.log").open("w"))
        while not (folder / "bus").exists():
            time.sleep(0.02)
        shell = Shell(folder, env)
        for step in (setting_up, lists, playing):
            step(folder, shell)
            print(step.__name__, "ok", flush=True)
        ending(folder, shell, env)
        print("ending ok")
        shell.program.stdin.close()
        same(shell.program.wait(), 0)
        log = (folder / "bus.log").read_text()
        assert "ERROR" not in log and "runtime error" not in log, log
        print("OPENFLIP_SPOTIFY_OK")
    except BaseException:
        if (folder / "bus.log").exists():
            print((folder / "bus.log").read_text()[-6000:], *Spotify.asked[-12:], sep="\n")
        raise
    finally:
        for program in (shell and shell.program, bus):
            if program:
                program.kill()
                program.wait()
        if "KEEP" not in os.environ:
            shutil.rmtree(folder, ignore_errors=True)


if __name__ == "__main__":
    main()
