#!/usr/bin/env python3
"""Take from AdGuard's list what hides "Open in app", and nothing else.

    python3 scripts/app-banners.py OUTPUT LIST.txt

The phone has no app store, but sites take its browser for a phone that has one. To renew
native/web/app-banners.txt, download this list and run the line above. scripts/web-blocklist.py puts the
file into the browser's table.

    https://filters.adtidy.org/extension/ublock/filters/20.txt    (AdGuard Mobile App Banners)

Every line stays as it is there, with the site in front. The list also has lines for newsletters, offers and
other boxes. So a line only stays if it says itself that it is about an app, and if it doesn't name a
question about cookies, a sign-in, a price or a warning. None stays for the sites in SIGN_IN."""
from pathlib import Path
import re
import runpy
import sys

LISTS = runpy.run_path(str(Path(__file__).with_name("web-blocklist.py")))
STORE = re.compile(r"(?:https?:)?//(?:[\w-]+\.)*(?:play\.google\.com|apps\.apple\.com|itunes\.apple\.com|app\.link|onelink\.me|page\.link|app\.goo\.gl|sng\.link|"
                   r"adjust\.com)[^\"'\]]*|play\.google\.com|apps\.apple\.com|itunes\.apple\.com|onelink\.me|app\.link|^(?:android|ios)-app:", re.I)
# The name that many sites give the whole page, and the start of the names that Angular makes
PAGE = re.compile(r"[.#]app(?![\w-])|\bid=\"?app\"?(?=\])|app-root|(?:^|(?<=[\s>+~(]))app-(?=[a-z])", re.I)
APP = re.compile(r"(?<![a-z])(?:apps?|apk|gta|aplicativo)(?![a-z])|(?-i:(?<=[a-z])Apps?(?![a-z]))|"
                 r"(?<![a-z])app(?:banner|store|install|download|promo|link|modal|popup|button|btn|bar)|"
                 r"google-?_?play|play-?_?store|itunes|smart-?_?(?:app-?_?)?banner|branch-(?:banner|journeys)", re.I)
KEEP = re.compile(r"cookie|consent|gdpr|privacy|log-?_?(?:in|on(?![a-z]))|sign-?_?(?:in|up|on)|regist|account|password|auth|member|pric|preis|prix|cost|fare|"
                  r"fee(?![a-z])|warn|alert|error|notice|notif|subscri|paywall|pay(?![a-z])|payment|checkout|basket|cart|order(?!-)|ticket|captcha|"
                  r"challenge|verif|secur|age-?_?gate", re.I)
# What goes wrong on these keeps somebody out of their account, and a banner there does no harm.
SIGN_IN = {"claude.ai", "accounts.google.com", "appleid.apple.com", "uber.com"}


def signs_in(sites):
    return any(site.endswith(tuple("." + name for name in SIGN_IN)) or site in SIGN_IN for site in re.split(r"[,|]", sites))


def about_app(text):
    """Whether a selector, an address or the name of a cookie says that it is about an app, and about nothing else."""
    words, found = STORE.subn("", text)
    words = PAGE.sub("", words)
    return bool(found or APP.search(words)) and not KEEP.search(words)


def shorten(text):
    date = re.search(r"^! TimeUpdated: (.+)$", text, re.M)
    rows, loose = {}, {}
    for line in LISTS["lines"](text):
        found = {}
        LISTS["hiding"](line, found)
        if not line.isascii() or not found and LISTS["parse"](line) is None:
            continue
        sites, mark, what = re.fullmatch(r"(.*?)(#@?#|$)(.*)", line).groups()
        if signs_in(sites):
            continue
        script = re.fullmatch(r"\+js\([\w-]+, *([^,]+),.*", what)
        style = re.fullmatch(r"(.+?):style\((.+)\)", what)
        if line.startswith("@@") or mark == "#@#" or about_app(script[1] if script else style[1] if style else what or sites):
            rows[line] = sites
        elif style and not re.search(r"display|visib|opacity|height|clip|transform|left|top: *-", style[2]):
            # Lets a page scroll again that the banner held
            loose[line] = sites
    known = {site for sites in rows.values() for site in sites.split(",")}
    rows.update((line, sites) for line, sites in loose.items() if known & set(sites.split(",")))
    return ["! Made by scripts/app-banners.py. THIRD-PARTY.md says whose list this is.",
            *([f"! Last modified: {date[1]}"] if date else []), *sorted(rows)]


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    rows = shorten(Path(sys.argv[2]).read_text(encoding="utf-8"))
    Path(sys.argv[1]).write_text("\n".join(rows) + "\n", encoding="ascii")
    print(f"{len(rows):,} lines")
