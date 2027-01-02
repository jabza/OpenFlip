#!/usr/bin/env python3
"""Keep lang/*.po and native/lang-words.c in step with the words in the screens.

    python3 scripts/lang.py           after changing a text or a translation
    python3 scripts/lang.py --check   fails if something is missing or stale
    python3 scripts/lang.py --fit DIR names what is too long for its place

The words are the texts inside T("...") and N_("..."), those that go to the
kit's functions that translate by themselves, the cities, and the web tools' own. A new text gets an
empty msgstr. T("Open|network") is the "Open" of a network, in the .po file its
msgctxt. --fit compares DIR/en/texts with the others. tests/languages.sh makes them.
"""
import argparse
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parent.parent
NATIVE, LANG = ROOT / "native", ROOT / "lang"
TARGET = NATIVE / "lang-words.c"
NAMES = "web/tools.json, a name"
CALL = re.compile(r"\b(T|N_|ui_keys(?:4|_around)?|ui_empty|ui_confirm|ui_note|say)\(")
CITY = re.compile(r'^    { ("[^"]+"), \d+,', re.M)
TEXT = re.compile(r'"((?:[^"\\]|\\.)*)"')
FORMAT = re.compile(r"%(?:%|[-+ 0#]*[\d*]*(?:\.[\d*]+)?(?:ll|l|z)?[a-zA-Z])")
ESCAPES = {"n": "\n", "t": "\t", '"': '"', "\\": "\\", "'": "'"}


def plain(text):
    text = re.sub(r"\\u([0-9a-fA-F]{4})", lambda m: chr(int(m[1], 16)), text)
    return re.sub(r"\\(.)", lambda m: ESCAPES[m[1]], text)


def quoted(text):
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


def sources():
    for path in sorted(NATIVE.rglob("*.c")) + sorted(NATIVE.rglob("*.h")):
        name = path.relative_to(NATIVE).as_posix()
        if not re.search(r"-test\.|fake|test\.h|^lang|^(ui|probe|device|phone|hue)/|^web/(tool-host|download)\.|words-en", name):
            yield name, path.read_text(encoding="utf-8")


def without_comments(code):
    return re.sub(r'("(?:[^"\\\n]|\\.)*")|//[^\n]*|/\*.*?\*/', lambda m: m[1] or " ", code, flags=re.S)


def argument_text(code, start):
    """What is between a call's brackets."""
    depth, at = 1, start
    while depth:
        m = re.compile(r'"(?:[^"\\]|\\.)*"|\'(?:[^\'\\]|\\.)*\'|[()]').search(code, at)
        depth += {"(": 1, ")": -1}.get(m[0], 0)
        at = m.end()
    return code[start:at - 1]


def words():
    """Each text with the files that show it."""
    found = {}
    for name, code in sources():
        if name == "zones.h":
            for m in CITY.finditer(code):
                found.setdefault(plain(m[1][1:-1]), set()).add(name)
        code = re.sub(r"^\s*#\s*define[^\n]*", "", without_comments(code), flags=re.M)
        for call in CALL.finditer(code):
            # Neighbouring pieces are one text. A nested T() is found by itself too.
            inside = re.sub(r'"\s*"', "", argument_text(code, call.end()))
            for m in TEXT.finditer(inside):
                text = plain(m[1])
                if re.search(r"[^\W\d_]", FORMAT.sub("", text)):
                    found.setdefault(text, set()).add(name)
    for tool in json.loads((NATIVE / "web/tools.json").read_text(encoding="utf-8")):
        found.setdefault(tool["name"], set()).add(NAMES)
        for row in tool["actions"]:
            for key in {"label", "prompt", "go"} & row.keys():
                found.setdefault(row[key], set()).add("web/tools.json")
    return found


def read_po(path):
    entries, field, entry = {}, None, {}
    for line in path.read_text(encoding="utf-8").splitlines() + [""]:
        m = re.match(r'(?:(msgctxt|msgid|msgstr)\s+)?"(.*)"$', line)
        if m:
            field = m[1] or field
            entry[field] = entry.get(field, "") + plain(m[2])
        elif not line.strip() and entry:
            key = entry.get("msgid", "") + ("|" + entry["msgctxt"] if "msgctxt" in entry else "")
            entries[key] = entry.get("msgstr", "")
            entry = {}
    return entries


def write_po(head, entries, found):
    out = [f'msgid ""\nmsgstr {quoted(head)}\n'.replace("\\n", '\\n"\n"').replace('\n""\n', "\n")]
    for key in sorted(found, key=lambda k: (k.lower(), k)):
        text, _, context = key.partition("|")
        # A long list changes with every new screen, and then no two branches merge.
        places = " ".join(sorted(found[key])) if len(found[key]) < 6 else "many"
        out.append(f"#: {places}\n" + (f"msgctxt {quoted(context)}\n" if context else "") +
                   f"msgid {quoted(text)}\nmsgstr {quoted(entries.get(key, ''))}\n")
    return "\n".join(out)


def problems(code, entries, found):
    for key in sorted(found):
        text, new = key.partition("|")[0], entries.get(key, "")
        if not new and found[key] <= {"zones.h", NAMES}:
            continue  # Most cities and all services are called the same
        if not new:
            yield f"{code}: no translation of {quoted(key)}"
        elif FORMAT.findall(text) != FORMAT.findall(new):
            yield f"{code}: other % signs in {quoted(new)}"
        elif text[:1].isspace() != new[:1].isspace() or text[-1:].isspace() != new[-1:].isspace():
            yield f"{code}: other spaces around {quoted(new)}"


def table(found, languages):
    keys = sorted(found, key=lambda k: k.encode())
    out = ["// Made by scripts/lang.py from lang/*.po. Don't edit.", '#include "lang-words.h"', "",
           "const char *const lang_keys[] = {"]
    # No number here: two branches that each add a text would always meet in it.
    out += [f"    {quoted(k)}," for k in keys] + ["};", "const int lang_words = (int)(sizeof lang_keys / sizeof *lang_keys);"]
    for code, head, entries in languages:
        out.append(f"static const char *const {code}[] = {{")
        out += [f"    {quoted(entries[k]) if entries.get(k) else 'NULL'}," for k in keys] + ["};"]
    out.append("const struct language languages[] = {")
    out.append('    { 0, "en", "English", NULL },')
    for code, head, entries in languages:
        number, name = (re.search(rf"^{f}: *(.*)$", head, re.M)[1] for f in ("X-OpenFlip-Number", "X-OpenFlip-Name"))
        out.append(f'    {{ {int(number)}, "{code}", {quoted(name)}, {code} }},')
    out += ["};", f"const int language_count = {len(languages) + 1};", ""]
    return "\n".join(out)


def fit(folder):
    """What the frames in another language cut off and those in English don't."""
    cut = {}
    for path in sorted(folder.glob("*/texts")):
        frame, all = "", cut.setdefault(path.parent.name, {})
        for text in path.read_text(encoding="utf-8").split("\0"):
            if text.startswith("#"):
                frame = text[1:]
            elif text.startswith("!"):
                all.setdefault(text[1:], frame)
    long = []
    for path in sorted(LANG.glob("*.po")):
        # Names and messages of the test's people may be cut. What ends in ours may not.
        ours = [FORMAT.sub("\0", text).lower() for text in read_po(path).values()
                if len(re.sub(r"[\W\d_]", "", FORMAT.sub("", text))) > 2]
        ends = re.compile("(?:" + "|".join(re.escape(t).replace("\0", ".*") for t in ours) + ")$", re.S)
        long += [f"{path.stem} {frame}: {text}" for text, frame in cut[path.stem].items()
                 if text not in cut["en"] and ends.search(text.lower())]
    print("\n".join(long) or "All texts fit")
    return bool(long)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--fit", type=Path, metavar="DIR")
    options = parser.parse_args()
    if options.fit:
        return fit(options.fit)
    check = options.check
    found, languages, wrong, files = words(), [], [], {}
    for path in sorted(LANG.glob("*.po")):
        entries = read_po(path)
        head = entries.pop("")
        languages.append((path.stem, head, entries))
        wrong += problems(path.stem, entries, found)
        files[path] = write_po(head, entries, found)
    files[TARGET] = table(found, languages)
    for path, text in files.items():
        if path.exists() and path.read_text(encoding="utf-8") == text:
            continue
        if check:
            wrong.append(f"{path.relative_to(ROOT)} is stale. Run scripts/lang.py.")
        else:
            path.write_text(text, encoding="utf-8", newline="\n")
    print("\n".join(wrong) or f"{len(found)} texts in {len(languages) + 1} languages")
    return bool(wrong) and check


if __name__ == "__main__":
    sys.exit(main())
