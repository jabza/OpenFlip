#!/usr/bin/env python3
"""Shorten the public lists against cookie notices and against "Open in app" to what the phone's browser can use.

    python3 scripts/cookie-notices.py OUTPUT LIST.txt...

Debian's package of uBlock Origin lacks these three, and their addresses always give the newest version.
So native/web/cookie-notices.txt and native/web/app-banners.txt are kept in the repository, and
scripts/web-blocklist.py puts them into the browser's table with the others. To renew them, download the
lists and run this, for the first file with the first two:

    https://ublockorigin.github.io/uAssets/thirdparties/easylist-cookies.txt    (EasyList Cookie List)
    https://ublockorigin.github.io/uAssets/filters/annoyances-cookies.txt       (uBlock filters, Cookie Notices)
    https://filters.adtidy.org/extension/ublock/filters/20.txt                  (AdGuard Mobile App Banners)

Every line stays as it is there. What web-blocklist.py would leave out is gone already."""
from pathlib import Path
import re
import runpy
import sys

LISTS = runpy.run_path(str(Path(__file__).with_name("web-blocklist.py")))


def useful(line):
    found = {}
    LISTS["hiding"](line, found)
    return bool(found) or LISTS["parse"](line) is not None


def shorten(texts):
    dates = [re.search(r"^! (?:Last modified|TimeUpdated): (.+)$", text, re.M) for text in texts]
    rows = dict.fromkeys(line for text in texts for line in LISTS["lines"](text) if line.isascii() and useful(line))
    return ["! Made by scripts/cookie-notices.py. THIRD-PARTY.md says whose lists these are.",
            *(f"! Last modified: {date[1]}" for date in dates if date), *sorted(rows)]


if __name__ == "__main__":
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    rows = shorten([Path(name).read_text(encoding="utf-8") for name in sys.argv[2:]])
    Path(sys.argv[1]).write_text("\n".join(rows) + "\n", encoding="ascii")
    print(f"{len(rows):,} lines")
