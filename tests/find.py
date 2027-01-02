"""native/find from the shell's question to its answer, with a curl that only exists here.

Runs on the PC: python3 -B tests/find.py"""
import ctypes
import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import time

REPO = Path(__file__).parent.parent
FLAGS = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-g"]
# Keeps what it was asked and gives back the next answer, or fails like curl without a connection.
CURL = """#!/usr/bin/python3
import json, os, sys
home = os.path.dirname(sys.argv[0])
with open(home + "/asked", "a") as log:
    log.write(json.dumps(sys.argv[1:]) + "\\n")
answers = json.load(open(home + "/answers"))
answer = answers.pop(0) if answers else None
json.dump(answers, open(home + "/answers", "w"))
if answer is None:
    sys.exit(6)
sys.stdout.write(answer)
"""
NOTHING, BUSY, FAILED, DONE = range(4)


class Find:
    def __init__(self, folder):
        self.folder = folder
        cc = os.environ.get("CC", "cc")
        subprocess.run([cc, *FLAGS, "-fsanitize=address,undefined", REPO / "native/find/service.c", "-lm", "-o", folder / "find"], check=True)
        subprocess.run([cc, *FLAGS, "-shared", "-fPIC", f'-DFIND_AT="{folder}/sock"', REPO / "native/find/client.c",
                        REPO / "native/find/lines.c", "-o", folder / "client.so"], check=True)
        (folder / "curl").write_text(CURL)
        (folder / "curl").chmod(0o755)
        self.lib = ctypes.CDLL(str(folder / "client.so"))
        self.lib.find_ask.argtypes = [ctypes.c_char, ctypes.c_bool, ctypes.c_double, ctypes.c_double, ctypes.c_char_p, ctypes.c_char_p]
        self.socket = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        self.socket.bind(f"{folder}/sock")
        self.socket.listen(4)
        self.socket.settimeout(5)

    def serve(self):
        """What systemd does: one process for each connection."""
        peer, _ = self.socket.accept()
        with peer:
            return subprocess.run([self.folder / "find"], stdin=peer, timeout=20,
                                  env={"PATH": f"{self.folder}:{os.environ['PATH']}"}).returncode

    def look(self):
        answer = ctypes.c_char_p()
        state = self.lib.find_look(ctypes.byref(answer))
        return state, answer.value.decode() if state == DONE else None

    def ask(self, what, words, *answers, here=(51.508, -0.1276), language="en"):
        """The state, the rows and the addresses that curl got."""
        (self.folder / "answers").write_text(json.dumps([a if a is None or isinstance(a, str) else json.dumps(a) for a in answers]))
        (self.folder / "asked").write_text("")
        self.lib.find_ask(what.encode(), bool(here), *(here or (0, 0)), language.encode(), words.encode())
        assert self.look()[0] == BUSY
        code = self.serve()
        state, text = self.look()
        assert self.look()[0] == NOTHING, "An answer comes once"
        asked = [json.loads(line) for line in (self.folder / "asked").read_text().splitlines()]
        assert all(a[-1].startswith("https://") and a[-2] == "--globoff" and "=https" in a for a in asked)
        return state, [line.split("\t") for line in text.splitlines()] if text is not None else code, asked


def place(name, lat, lon, **address):
    return {"lat": str(lat), "lon": str(lon), "name": name, "address": address}


def check_places(find):
    state, rows, asked = find.ask("p", "caf\u00e9 & bar", [
        place("St Martin-in-the-Fields", 51.508768, -0.126745, road="Trafalgar Square", city="London", postcode="WC2N 4JJ"),
        place("", 51.5034, -0.1276, house_number="10", road="Downing Street", city="London", postcode="SW1A 2AA"),
        place("Whitehall", 51.5044, -0.1263, road="Whitehall", city="London"),
        place("Whitehall", 51.5051, -0.1264, road="Whitehall", city="London"),          # the same street again
        place("London", 51.5074, -0.1278, city="London", state="England"),
        place("Nowhere", 151, 0), place("", 51.5, -0.1), {"lat": 5, "lon": None}])
    assert state == DONE
    assert rows == [["51.508768", "-0.126745", "St Martin-in-the-Fields", "Trafalgar Square, London WC2N 4JJ"],
                    ["51.503400", "-0.127600", "10 Downing Street", "London SW1A 2AA"],
                    ["51.504400", "-0.126300", "Whitehall", "London"],
                    ["51.507400", "-0.127800", "London", "England"]], rows
    (args,) = asked
    assert args[-3] == "q=caf\u00e9 & bar" and args[-4] == "--data-urlencode"
    assert "viewbox=-0.9,52.0,0.7,51.0" in args[-1] and "51.50" not in args[-1] and "bounded" not in args[-1] and "accept-language=en" in args[-1]
    # Without a place to start from, anywhere will do.
    state, rows, asked = find.ask("p", "Leeds", [], here=None, language="de")
    assert (state, rows) == (DONE, []) and "viewbox" not in asked[0][-1] and "accept-language=de" in asked[0][-1]


def check_country(find):
    # One of that name here and one far away, which says so. So does any while nobody knows where here is.
    two = [place("King's Cross", 51.5323, -0.1240, city="London", country="United Kingdom"),
           place("Kings Cross", 29.97, -95.41, city="Houston", country="United States"), place("France", 46.6, 1.9, country="France")]
    assert [r[3] for r in find.ask("p", "kings cross", two)[1]] == ["London", "Houston, United States", ""]
    assert [r[3] for r in find.ask("p", "kings cross", two, here=None)[1]] == ["London, United Kingdom", "Houston, United States", ""]


def check_near(find):
    far, close = place("Far", 51.515, -0.1276, road="A"), place("Close", 51.5085, -0.1276, road="B")
    state, rows, asked = find.ask("n", "cafe", [far, close, place("Middle", 51.511, -0.1276)])
    assert state == DONE and [r[2] for r in rows] == ["Close", "Middle", "Far"] and len(asked) == 1
    assert "&bounded=1" in asked[0][-1] and "q=[amenity=cafe]" in asked[0]
    # Few around the corner: look in the whole town too.
    state, rows, asked = find.ask("n", "shop=supermarket", [far], [far, close])
    assert state == DONE and len(rows) == 2 and len(asked) == 2 and "q=[shop=supermarket]" in asked[1]
    assert asked[0][-1] != asked[1][-1]


def check_address(find):
    state, rows, asked = find.ask("a", "", place("", 51.5, -0.12, house_number="2", road="High Street", town="Ely", postcode="CB7"))
    assert state == DONE and rows == [["51.508000", "-0.127600", "2 High Street", "Ely CB7"]], rows
    assert "reverse?" in asked[0][-1] and "lat=51.50800&lon=-0.12760" in asked[0][-1]


def check_articles(find):
    raw = r'{"pages":[{"title":"Caf\u00e9 \ud83d\ude00 \"A\\B\"","description":"two\nlines\tand a tab"},{"title":"Plain","description":null},{"title":""}]}'
    state, rows, asked = find.ask("w", "caf", raw, here=None, language="fr")
    assert state == DONE and rows == [['Caf\u00e9 \U0001f600 "A\\B"', "two lines and a tab"], ["Plain", ""]], rows
    assert asked[0][-1].startswith("https://fr.wikipedia.org/")
    # A long list stays within one packet.
    state, rows, _ = find.ask("w", "a", {"pages": [{"title": "\u00e9" * 150, "description": "\u00e9" * 300}] * 60})
    assert state == DONE and 10 < len(rows) < 60 and all(set(r[0]) | set(r[1]) == {"\u00e9"} for r in rows)


def check_failures(find):
    for answer in (None, "", "{", "[{", '{"error":"busy"}', "<html>", "[" * 200000, " " * 300000, '[{"lat":"1","lon":"1","name":"\\'):
        state, code, _ = find.ask("p", "x", answer)
        assert state == FAILED and code == 0, (str(answer)[:20], state, code)
    # Questions that the shell never asks.
    for what, words, here, language in (("x", "a", None, "en"), ("p", "a", None, "e/"), ("p", "a", None, "eng"), ("n", "a]&x", (1, 1), "en"),
                                        ("n", "CAFE", (1, 1), "en"), ("a", "words", (1, 1), "en")):
        state, code, asked = find.ask(what, words, [], here=here, language=language)
        assert state == FAILED and code == 1 and not asked, (what, words, state)
    # Nobody there, a question that is dropped, and one that is too long.
    find.lib.find_ask(b"p", False, 0, 0, b"en", b"x" * 600)
    assert find.look()[0] == FAILED and find.look()[0] == NOTHING
    find.lib.find_ask(b"p", False, 0, 0, b"en", b"x")
    find.lib.find_ask(b"\0", False, 0, 0, b"", b"")
    assert find.look()[0] == NOTHING
    find.socket.accept()[0].close()
    find.socket.close()
    find.lib.find_ask(b"p", False, 0, 0, b"en", b"x")
    assert find.look()[0] == FAILED


if __name__ == "__main__":
    started = time.time()
    with tempfile.TemporaryDirectory() as folder:
        find = Find(Path(folder))
        for check in (check_places, check_country, check_near, check_address, check_articles, check_failures):
            check(find)
    print(f"OPENFLIP_FIND_OK {time.time() - started:.1f} s")
