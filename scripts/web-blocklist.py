#!/usr/bin/env python3
"""Compile uBlock Origin's own filter lists into the one table that the browser looks up.

    python3 scripts/web-blocklist.py OUTPUT [PACKAGE.deb]

The lists (EasyList, EasyPrivacy, uBlock's filters and URLhaus) come in Debian's package, which is
downloaded once to $WORK and checked. native/web/blocklist.h reads the table and describes its
format. It holds the filters for requests, and what to hide on the pages of one site. These stay out,
because the phone couldn't do them or has no use for them: what to hide on every site, scripts and
replacements, filters that only look at the page's own address, at windows that open or at headers,
and regular expressions."""
from collections import Counter
import hashlib
import io
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tarfile
import urllib.request

NAME = "webext-ublock-origin-firefox_1.67.0+dfsg-1_all.deb"
SHA256 = "c3fc4f24d958fd0c01c157727a53a0eaab9c49279a65c83b7f651e4b3477f9a4"
SOURCES = ["https://deb.debian.org/debian/pool/main/u/ublock-origin/" + NAME,
           "https://snapshot.debian.org/file/855888b736789583ff899136d3df6232c2a452d2"]
LISTS = ["thirdparties/easylist/easylist.txt", "thirdparties/easylist/easyprivacy.txt",
         "ublock/filters.min.txt", "ublock/privacy.min.txt", "ublock/badware.min.txt",
         "ublock/unbreak.min.txt", "ublock/quick-fixes.min.txt",
         "thirdparties/urlhaus-filter/urlhaus-filter-online.txt"]
# The lists against cookie notices and "Open in app" aren't in the package. See scripts/cookie-notices.py.
KEPT = [Path(__file__).resolve().parents[1] / "native/web" / name for name in ("cookie-notices.txt", "app-banners.txt")]
# Uber says in such a box why it can't send a car, and the web tools have a style of their own. Claude's page uses
# the last one for any distance to the bottom, so its buttons could go with the cookie notice. YouTube's way to
# sign in goes with the list against "Open in app".
OWN = """
m.uber.com,auth.uber.com#@#[data-baseweb="toaster"]
m.uber.com,auth.uber.com#@#.banner--bottom
claude.ai#@#.bottom-2
m.youtube.com#@#.mobile-topbar-header-sign-in-button
"""
# A shop or a bank asks one of these firms whether a robot or a thief is there. EasyPrivacy counts them as
# trackers. But a browser that doesn't answer is what they look for, so the site then refuses a sign-in or a payment.
CHECKS = ["arkoselabs.com", "captcha-delivery.com", "cdn-scripts.signifyd.com", "datadome.co", "forter.com", "geetest.com",
          "hcaptcha.com", "iesnare.com", "iovation.com", "m.stripe.com", "m.stripe.network", "online-metrix.net", "perimeterx.net", "px-cdn.net",
          "px-client.net", "px-cloud.net", "riskified.com", "sift.com", "siftscience.com", "hexagon-analytics.com"]
OWN += "".join(f"@@||{host}^\n" for host in CHECKS) + "@@/akam/13/*\n"

# As in native/web/blocklist.h
ALLOW, IMPORTANT, FIRST, THIRD, HOST = 1, 2, 4, 8, 16
IMAGE, STYLE, FRAME, OTHER = 1, 2, 4, 8
ANY = IMAGE | STYLE | FRAME | OTHER
ANYWHERE = 255
TYPES = {"image": IMAGE, "stylesheet": STYLE, "css": STYLE, "subdocument": FRAME, "frame": FRAME,
         "script": OTHER, "xmlhttprequest": OTHER, "xhr": OTHER}
# The browser can't tell these from a script. They only count in an exception.
UNSEEN = {"font", "media", "object", "ping", "beacon", "websocket", "other", "webrtc"}
# Only the page itself, or a window: the browser never blocks the first and never opens the second.
NEVER = {"popup", "popunder", "document", "doc", "main_frame"}
PARTY = {"third-party": THIRD, "3p": THIRD, "~first-party": THIRD, "~1p": THIRD,
         "~third-party": FIRST, "~3p": FIRST, "first-party": FIRST, "1p": FIRST}
TRUE = {"ext_ublock", "env_mobile"}
HOSTNAME = re.compile(r"(?:[a-z0-9_-]+\.)+[a-z0-9-]*[a-z][a-z0-9-]*")
MAGIC = b"OFBLOCK2"
# What uBlock Origin does with a script of its own instead of CSS.
PROCEDURE = re.compile(r":(?:has-text|matches-\w+|matches-css-\w+|min-text-length|others|upward|xpath|watch-attr|remove\w*|"
                       r"contains|if|if-not|nth-ancestor|shadow|-abp-[\w-]+|style)\(")


def digest(text, bits=64):
    """FNV-1a, as blocklist.h calculates it from the end of a name to its start."""
    value = 0xcbf29ce484222325
    for byte in reversed(text.encode("ascii")):
        value = (value ^ byte) * 0x100000001b3 & 0xffffffffffffffff
    return value if bits == 64 else (value ^ value >> 32) & 0xffffffff


def lines(text):
    """Without comments and without the parts that are for another browser."""
    active = [True]
    for line in text.splitlines():
        line = line.strip()
        if line.startswith("!#if "):
            words = re.sub(r"\w+", lambda m: str(m[0] in TRUE), line[5:])
            words = words.replace("&&", " and ").replace("||", " or ").replace("!", " not ")
            if not re.fullmatch(r"(?:True|False|and|or|not|[() ])+", words):
                raise ValueError(f"Unknown condition: {line}")
            active.append(active[-1] and eval(words))
        elif line == "!#else":
            active[-1] = active[-2] and not active[-1]
        elif line == "!#endif":
            active.pop()
        elif active[-1] and line and line[0] != "!" and not line.startswith("[Adblock"):
            yield line


def parse(line):
    """Return (pattern, flags, types, sites, other sites, filter to withdraw), or None."""
    if re.search(r"#@?[$?%^]*#", line) or " " in line:
        return None
    flags, types, without, sites, others, withdraw = 0, 0, 0, [], [], False
    if line.startswith("@@"):
        flags, line = ALLOW, line[2:]
    if line.startswith("/") and line.endswith("/") and len(line) > 1:
        return None
    # A dollar sign may also be part of the address.
    pattern, _, options = line.rpartition("$")
    if not _ or not re.fullmatch(r"[\w~-]+(=.*)?", options.split(",")[0]):
        pattern, options = line, ""
    if not pattern.isascii() or len(pattern) > 1 and pattern[0] == pattern[-1] == "/":
        return None
    never = False
    for option in filter(None, options.split(",")):
        name, _, value = option.partition("=")
        if name in PARTY:
            flags |= PARTY[name]
        elif name in TYPES:
            types |= TYPES[name]
        elif name in UNSEEN:
            types |= OTHER if flags & ALLOW else 0
            never = True
        elif name[0] == "~" and name[1:] in UNSEEN:
            pass
        elif name[0] == "~" and name[1:] in TYPES:
            # Scripts, sounds and the rest are one kind here, so only the other three can be left out.
            without |= TYPES[name[1:]] & ~OTHER
        elif name == "all":
            types |= ANY
        elif name in NEVER:
            never = True
        elif name in ("domain", "from"):
            for site in value.split("|"):
                (others if site[0] == "~" else sites).append(site.lstrip("~"))
        elif name == "important":
            flags |= IMPORTANT
        elif name == "badfilter":
            withdraw = True
        elif name in ("redirect", "match-case", "_", "empty", "mp4") or name.startswith("~") and name[1:] in NEVER:
            pass
        else:
            return None
    if never and not types:
        return None
    types = (types or ANY) & ~without
    wanted = [site for site in sites if HOSTNAME.fullmatch(site)]
    others = [site for site in others if HOSTNAME.fullmatch(site)]
    if sites and not wanted or not types or flags & FIRST and flags & THIRD:
        return None
    return pattern.lower(), flags, types, tuple(sorted(wanted)), tuple(sorted(others)), withdraw


# A cookie that the site sets for a no, so that it doesn't ask at all. The lists have some for a yes, too.
ANSWER = re.compile(r"(?:trusted-)?set-(cookie|local-storage-item)(?:-reload)?")
NO = re.compile(r"0|f|n|no|none|off|false|closed?|hid(?:e|den)|dismiss(?:ed)?|den(?:y|ied)|reject(?:ed|all)?|refused?|declined?|disabled?|"
                r"disallow(?:ed)?|forbidden|never|opt-?out|(?:only-?)?(?:necessary|essentials?|required|functional|mandatory|minimal|technical)(?:-?only)?", re.I)
SEEN = re.compile(r"1|y|yes|ok|on|true|seen|viewed|shown", re.I)
# Such a name makes it one that only says that the question was there.
ASKED = re.compile(r"clos|dismiss|hid(?:e|den)|seen|shown|notice|notif|banner|message|popup|viewed|read|declin|reject|refus|necessary|essential", re.I)
AGREED = re.compile(r"accept|agree|allow|approv|grant|consent|opt.?in|analy|market|track|stat|ads|advert|perform|prefer|social|third|personal", re.I)
KIND = r"(?:analytic\w*|statisti\w*|market\w*|advert\w*|ads?(?:[_ -]?\w+)?|target\w*|track\w*|performance|C000[2-4])"
OFF = re.compile(KIND + r"\W{0,4}(?:false|denied|0|no|off)\b", re.I)
ON = re.compile(KIND + r"\W{0,4}(?:true|granted|1|yes|on|allow\w*|accept\w*)\b|accept|agree|premium|subscri", re.I)


def answer(text):
    """The name and the value that one filter sets, if it clearly is a no: as kind, name, value."""
    parts = [part.strip() for part in re.split(r"(?<!\\),", text)]
    found = ANSWER.fullmatch(parts[0])
    # A value in quotes may have commas.
    if not found or len(parts) < 3:
        return None
    rest = text.split(",", 2)[2].strip()
    quoted = re.match(r"(['\"`])(.*?)\1\s*(?:,|$)", rest)
    name, value = parts[1], quoted[2] if quoted else parts[2].replace("\\,", ",")
    if not re.fullmatch(r"[\w.-]{1,64}", name) or not re.fullmatch(r"[ -~]{1,300}", value) or re.search(r"[\\$]", value):
        return None
    if re.search(r"\bdomain\s*,", rest):
        return None
    if NO.fullmatch(value):
        good = not re.search(r"closed|dismiss|hid", value, re.I) or not AGREED.search(name) or ASKED.search(name)
    elif SEEN.fullmatch(value):
        good = ASKED.search(name) and not AGREED.search(name)
    else:
        good = OFF.search(value) and not ON.search(value)
    return (found[1][0], name, value) if good else None


def hiding(line, styles):
    """Add what one filter hides, by site. A selector with - in front is an exception."""
    script = re.fullmatch(r"([^#\s/]+)##\+js\((.+)\)", line)
    found = script and answer(script[2])
    if found:
        # As the page's script takes it: native/web/tool-host.c puts it between brackets.
        for site in script[1].split(","):
            if re.fullmatch(r"(?:[a-z0-9_-]+\.)+(?:\*|[a-z0-9-]+)", site):
                styles.setdefault(site, {})["=" + json.dumps(found, separators=(",", ":")), ""] = None
        return
    found = re.fullmatch(r"([^#\s/]+)(#@?#)([^\s+^].*)", line)
    if not found or not found[3].isascii():
        return
    selector, declaration = found[3], ""
    style = re.fullmatch(r"(.+?):style\(([^{}()\\]+)\)", selector)
    if style:
        selector, declaration = style[1], style[2]
    if PROCEDURE.search(selector) or re.search(r"[{}\\]|/\*", selector):
        return
    # Such short names come from a machine and mean something else after the site's next
    # change. uBlock Origin's lists follow within days, these are as old as the system.
    if re.fullmatch(r"(?:\.[\w-]{1,3})+", selector):
        return
    for site in found[1].split(","):
        hide = (found[2] == "##") != (site[0] == "~")
        if re.fullmatch(r"(?:[a-z0-9_-]+\.)+(?:\*|[a-z0-9-]+)", site.lstrip("~")):
            styles.setdefault(site.lstrip("~"), {})[("" if hide else "-") + selector, declaration] = None


def compile_lists(texts):
    filters, withdrawn, styles = {}, set(), {}
    for text in texts:
        for line in lines(text):
            hiding(line, styles)
            bare = re.fullmatch(r"@@\|\|([a-z0-9.-]+)\^\$(?:elemhide|ehide|specifichide|shide)", line)
            if bare:
                styles.setdefault(bare[1], {})["-*", ""] = None
            found = parse(line)
            if found:
                if found[5]:
                    withdrawn.add(found[:5])
                else:
                    filters[found[:5]] = None
    hosts, rules, loose = {}, [], []
    for rule in filters:
        pattern, flags, types, sites, others = rule
        if rule in withdrawn:
            continue
        start = ""
        if HOSTNAME.fullmatch(pattern):
            pattern = "||" + pattern + "^"
        anchored = re.match(r"\|\|([a-z0-9_.-]+)(.*)", pattern)
        if anchored and HOSTNAME.fullmatch(anchored[1]) and (not anchored[2] or anchored[2][0] in "^/:?"):
            name, rest = anchored[1], anchored[2]
            if rest in ("", "^", "^*") and types == ANY and not sites and not others and not flags & ~THIRD:
                hosts[name] = hosts.get(name, True) and bool(flags & THIRD)
                continue
            rules.append((digest(name, 32), flags | HOST, types, sites, others, rest or "^", ANYWHERE))
            continue
        if pattern.startswith("||"):
            start, pattern = "||", pattern[2:]
        elif pattern.startswith("|"):
            start, pattern = "|", pattern[1:]
        loose.append((start, pattern, flags, types, sites, others))
    # A filter without a name is found by one whole word of it, the rarest one.
    words = Counter()
    choices = []
    for start, pattern, *_ in loose:
        text = start + pattern
        found = {text[m.start():m.end()] for m in re.finditer(r"[a-z0-9]+", text)
                 if m.end() - m.start() > 1 and m.start() and text[m.start() - 1] != "*" and
                 m.end() < len(text) and text[m.end()] != "*"}
        found -= {"http", "https", "com", "www"}
        choices.append(found)
        words.update(found)
    lost = []
    for (start, pattern, flags, types, sites, others), found in zip(loose, choices):
        if not found:
            lost.append(start + pattern)
            continue
        word = min(found, key=lambda w: (words[w], -len(w), w))
        pattern = {"|": "", "||": "*|"}.get(start, "*") + pattern
        # How far the word is from the start, if that is always the same.
        before = re.search(rf"(?<![a-z0-9]){word}(?![a-z0-9])", pattern).start()
        fixed = pattern[0] == "*" and "*" not in pattern[1:before] and before <= ANYWHERE
        rules.append((digest(word, 32), flags, types, sites, others, pattern, before - 1 if fixed else ANYWHERE))
    # A shorter name or one without conditions makes the longer one needless.
    def needless(name, third):
        parts = name.split(".")
        return any(hosts.get(".".join(parts[i:]), None) is not None and (third or not hosts[".".join(parts[i:])])
                   for i in range(1, len(parts) - 1))
    names = sorted(digest(name) & ~1 | third for name, third in hosts.items() if not needless(name, third))
    index, blob = [], bytearray()
    for key, flags, types, sites, others, pattern, before in sorted(rules):
        pattern = pattern[:-1] if pattern.endswith("|") else pattern.rstrip("*") + "*"
        pattern = re.sub(r"\*+", "*", pattern)
        index.append((key, len(blob)))
        blob += struct.pack("<BBHHBx", flags, types, len(sites), len(others), before)
        blob += struct.pack(f"<{len(sites) + len(others)}I", *(digest(s, 32) for s in sites + others))
        blob += pattern.encode("ascii") + b"\0"
        blob += bytes(-len(blob) % 4)
    # Each selector once, however many sites have it. An exception without anything
    # on a site or the ones above it has nothing to do.
    hidden = {selector for site in styles.values() for selector, _ in site if selector[0] != "-"}
    looks, texts = [], bytearray()
    places = {}
    for site, rows in styles.items():
        for selector, declaration in rows:
            if selector[0] == "-" and selector != "-*" and selector[1:] not in hidden:
                continue
            text = selector + "\t" + declaration if declaration else selector
            if text not in places:
                places[text] = len(texts)
                texts += text.encode("ascii") + b"\0"
            looks.append((digest(site, 32), places[text]))
    texts = texts or b"\0"
    texts += bytes(-len(texts) % 4)
    head = struct.pack("<8s6I", MAGIC, len(names), len(index), len(looks), len(blob), len(texts), 0)
    table = (head + struct.pack(f"<{len(names)}Q", *names) +
             b"".join(struct.pack("<II", *row) for row in index + sorted(looks)) + blob + texts)
    return table, {"hosts": len(names), "rules": len(index), "styles": len(looks), "lost": len(lost)}


def package(path):
    if not path.exists():
        for url in SOURCES:
            try:
                with urllib.request.urlopen(url, timeout=60) as reply:
                    data = reply.read(20_000_000)
            except OSError:
                continue
            if hashlib.sha256(data).hexdigest() == SHA256:
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
                break
        else:
            raise ValueError("No source has the filter lists")
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != SHA256:
        raise ValueError(f"Not the pinned filter lists: {path}")
    return data


def read(data):
    """The lists in a Debian package, which is an ar archive around data.tar."""
    at = 8
    while at < len(data):
        name, size = data[at:at + 16].decode().strip(" /"), int(data[at + 48:at + 58])
        body = data[at + 60:at + 60 + size]
        at += 60 + size + size % 2
        if name.startswith("data.tar"):
            if name.endswith(".zst"):
                body = subprocess.run(["zstd", "-dc"], input=body, stdout=subprocess.PIPE, check=True).stdout
            with tarfile.open(fileobj=io.BytesIO(body)) as archive:
                files = {m.name.split("/assets/")[-1]: m for m in archive if "/assets/" in m.name and m.isfile()}
                return [archive.extractfile(files[name]).read().decode("utf-8") for name in LISTS]
    raise ValueError("The package has no data")


if __name__ == "__main__":
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    try:
        work = Path(os.environ.get("WORK", Path.home() / ".cache/openflip"))
        source = Path(sys.argv[2]) if len(sys.argv) == 3 else work / NAME
        table, counts = compile_lists([*read(package(source)), *(path.read_text(encoding="ascii") for path in KEPT), OWN])
        Path(sys.argv[1]).write_bytes(table)
        print(f"{counts['hosts']:,} names, {counts['rules']:,} other filters and {counts['styles']:,} things to hide in {len(table):,} bytes, "
              f"{counts['lost']} left out without a whole word")
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        sys.exit(f"web-blocklist: {exc}")
