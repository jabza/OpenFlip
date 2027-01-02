"""Compile the web tools in native/web/tools.json, and the scripts and styles they need, into C.

Actions are the rows of a tool's start screen: first the field, if there is one, then rows. What an
action asks for before it opens comes from the phone's own screens: words, an article,
a place or what is near, or a journey by train. Tickets are on the phone itself and have no address. The start screen offers words again later, unless the action has "once". Its address takes the answer, as native/web/tool.h says. With a second address in
"here", it can start from where the phone is. If the only one has the place to start from in it, the phone asks
for that where it doesn't know it. A journey has one in "back" too, for there and back. "go" is a button, on a screen that shows where from and where to before. Ways are for the page of a place. A direct tool opens its
first action at once and has its start screen behind it. A site that changes its page by
itself can name one in "ahead", which the phone opens while people still choose on the start screen, and how
the pages begin that it can go on to from there in "leads". "login" is how the address begins that signs
somebody in, up to the path to go on to. An action with "account" needs that. A tool with one offers to sign in
for as long as nobody is, which the site's own script tells in data-openflip-account on the page. "plain" is how the
pages begin that take the "Android" in the browser's name for an old phone, and get a name without it. One with location may know where the phone is.
Zoom is the percentage at which the site's layout for phones fits 240 pixels. Origins are complete,
without wildcards, and IDs never change.

What fits a site to the phone is in native/web/sites, in files with its name: m.uber.com.css for that host,
and wikipedia.org.css for all that end in it. Browser takes each of these styles too. What only makes sense next
to the tool's own screens, such as leaving out the site's search, is in m.youtube.com.tool.css, and Browser
doesn't have it. A script runs in the page itself, before its own, and is for the tool alone."""
import json
from pathlib import Path
import re

ROOT = Path(__file__).parent.parent
SITES = ROOT / "native/web/sites"
ICONS = ROOT / "native/ui/icons.h"
SHAPES = ["field", "row", "way"]
# What each of them puts into the address.
ASKS = {"open": set(), "words": {"text"}, "article": {"text"}, "place": {"tolat", "tolon", "to"}, "near": set(),
        "train": {"origin", "destination", "when", "who"}, "tickets": set()}
ALWAYS, HERE, BACK = {"lang"}, {"lat", "lon", "from"}, {"back"}
FLAGS = ["media", "direct", "location", "bar"]
LANGUAGES = ["en", *sorted(p.stem for p in (ROOT / "lang").glob("*.po"))]
KNOWN = {"id", "name", "symbol", "url", "origins", "zoom", "actions", "ahead", "leads", "login", "plain", *FLAGS}


def literal(text):
    if not text or not text.isascii() or not text.isprintable() or text != text.strip():
        raise ValueError(f"Invalid native text: {text!r}")
    return json.dumps(text)


def target(url, origins):
    # Built-in launch targets only. Runtime navigation still needs host policy.
    origin, slash, path = url[8:].partition("/")
    if (not slash or "https://" + origin not in origins or not url.startswith("https://")
            or not re.fullmatch(r"[\w./%:@,-]*(\?[\w=&.,+;%-]+)?(#[\w=/.-]+)?", path, re.ASCII)
            or any(part in (".", "..") for part in path.split("/"))):
        raise ValueError(f"Invalid launch target: {url!r}")
    return origin


def action(row, origins):
    shape, ask = row.get("shape", "row"), row.get("ask", "open")
    if (set(row) - {"shape", "ask", "label", "url", "here", "back", "account", "go", "once"} or
            row.get("account", True) is not True or row.get("once", True) is not True or "once" in row and ask != "words" or
            shape not in SHAPES or ask not in ASKS or
            (shape == "field") != (ask in ("words", "article", "place", "train")) or shape == "way" and ask != "open" or
            ("back" in row) != (ask == "train") or ("url" in row) == (ask == "tickets")):
        raise ValueError(f"Invalid action: {row}")
    fits = ALWAYS | (ASKS["place"] if shape == "way" else ASKS[ask])
    for key in ("url", "here", "back"):
        names = set(re.findall("{(.*?)}", row.get(key, "")))
        begins = shape == "way" or ask == "place"
        more = {"url": HERE if begins else set(), "here": HERE, "back": BACK}[key]
        if (names - fits - more or key in row and key != "url" and not names & more or
                key == "url" and names & HERE and "here" in row or key == "url" and "go" in row and not (ask == "place" and names >= HERE)):
            raise ValueError(f"Invalid action: {row}")
        # {lang} is part of a host. Each language has to be among the tool's sites.
        for lang in LANGUAGES if "lang" in names else [""]:
            if key in row:
                target(re.sub("{.*?}", "0", row[key].replace("{lang}", lang)), origins)
    fields = [f".shape = WEB_{shape.upper()}", f".ask = WEB_{ask.upper()}", f".label = {literal(row['label'])}"]
    fields += [f".{key} = {literal(row[key])}" for key in ("url", "here", "back") if key in row]
    fields += [f".go = {literal(row['go'])}"] if "go" in row else []
    fields += [f".{flag} = true" for flag, on in (("account", "account" in row), ("once", "once" in row), ("start", set(re.findall("{(.*?)}", row.get("url", ""))) & HERE)) if on]
    return "{ " + ", ".join(fields) + " }"


def style(path):
    # Comments explain the file here. The phone needs only the rules.
    text = re.sub(r"/\*.*?\*/", "", path.read_text(encoding="utf-8"), flags=re.S)
    if "@import" in text or "url(" in text:
        raise ValueError(f"A style may not load anything: {path.name}")
    return " ".join(text.split())


def code(path):
    # Indents and comments help whoever reads the file. The phone needs neither.
    lines = (line.strip() for line in path.read_text(encoding="ascii").splitlines())
    return "\n".join(line for line in lines if line and not line.startswith("//"))


def part(site, kind):
    path = SITES / (site + kind)
    return {".css": style, ".js": code}[path.suffix](path) if path.exists() else ""


def fitted():
    """The sites in native/web/sites, without the end that says what each file is."""
    sites = {re.sub(r"(\.tool)?\.css$|\.js$", "", path.name) for path in SITES.iterdir()}
    if wrong := [site for site in sites if not re.fullmatch(r"(?:[a-z0-9-]+\.)+[a-z]+", site)]:
        raise ValueError(f"Not the name of a site: {wrong}")
    return sorted(sites)


def fits(origins):
    """What native/web/sites has for these: {site: (its origins, style, script)}"""
    result = {}
    for site in fitted():
        its = [o for o in origins if o == "https://" + site or o.endswith("." + site)]
        if its:
            css, js = " ".join(filter(None, (part(site, ".css"), part(site, ".tool.css")))), part(site, ".js")
            result[site] = its, *(json.dumps(text) if text else "NULL" for text in (css, js))
    return result


# Browser takes every style along, for the same pages. A style can only hide and move things. Browser gets no script,
# as that runs in the page.
def browser_sites():
    rows = ("    { .pages = (const char *const[]){" + literal(f"https://*.{site}/*") + ", NULL},\n"
            f"      .style = {json.dumps(part(site, '.css'))} }}," for site in fitted() if part(site, ".css"))
    return "\n".join(["static const struct web_site browser_sites[] __attribute__((unused)) = {", *rows, "};"])


def compile_registry(tools, icons):
    if not tools:
        raise ValueError("Missing native tool")
    result = ["/* Generated by scripts/web-tools-header.py */", "static const struct web_tool web_tools[] = {"]
    ids, names = {"browser", "offline"}, {"Browser"}
    for tool in tools:
        key, name, origins, actions = tool["id"], tool["name"], tool["origins"], tool["actions"]
        zoom, symbol = tool["zoom"], tool["symbol"]
        flags = {name: tool.get(name, False) for name in FLAGS}
        shapes = [a.get("shape", "row") for a in actions]
        # The start screen has the field first. A direct tool has it after what it opens.
        order = [SHAPES.index(shape) for shape in shapes[flags["direct"]:]]
        asks = {a.get("ask", "open") for a in actions}
        if (not re.fullmatch("[a-z][a-z0-9-]{0,22}", key) or key in ids or name in names or
                not isinstance(origins, list) or
                any(not re.fullmatch(r"https://(?:[a-z0-9-]+\.)+[a-z]+", o) for o in origins) or
                not isinstance(zoom, int) or not 50 <= zoom <= 200 or symbol not in icons or
                any(not isinstance(flag, bool) for flag in flags.values()) or set(tool) - KNOWN or
                any("here" in a or "{lat}" in a.get("url", "") for a in actions) and not flags["location"] or
                flags["direct"] and (not actions or set(actions[0]) - {"label", "url", "here"}) or
                not actions or order != sorted(order) or order.count(0) > 1 or
                # A place that was found has a page with ways, or goes to the action that asks for places.
                "near" in asks and "way" not in shapes or "way" in shapes and "place" not in asks):
            raise ValueError(f"Invalid web tool: {key}")
        ids.add(key)
        names.add(name)
        host, sites = target(tool["url"], origins), fits(origins)
        if "ahead" in tool and target(tool["ahead"], origins) != target(tool["leads"], origins):
            raise ValueError(f"A site only leads to its own pages: {key}")
        if ("login" in tool) != any("account" in a for a in actions):
            raise ValueError(f"An account is for some of the actions: {key}")
        if "login" in tool:
            target(tool["login"] + "%2F", origins)
        if "plain" in tool:
            target(tool["plain"], origins)
        result += [
            f"    {{ .id = {literal(key)}, .name = {literal(name)}, .icon = UI_ICON_{symbol.upper()},",
            f"      .url = {literal(tool['url'])}, .host = {literal(host)},",
            *([f"      .ahead = {literal(tool['ahead'])}, .leads = {literal(tool['leads'])},"] if "ahead" in tool else []),
            *([f"      .login = {literal(tool['login'])},"] if "login" in tool else []),
            *([f"      .plain = {literal(tool['plain'])},"] if "plain" in tool else []),
            f"      .zoom = {zoom}, " + "".join(f".{name} = true, " for name, flag in flags.items() if flag),
            f"      .site_count = {len(sites)}, .sites = (const struct web_site[]){{",
            *("        { .pages = (const char *const[]){" + ", ".join(literal(o + "/*") for o in its) + ", NULL},\n"
              f"          .style = {css},\n          .script = {js} }}," for its, css, js in sites.values()),
            "      },",
            "      .origins = (const char *const[]){" + ", ".join(map(literal, origins)) + ", NULL},",
            f"      .action_count = {len(actions)}, .actions = (const struct web_action[]){{",
            *(f"        {action(a, origins)}," for a in actions),
            "    } },",
        ]
    return "\n".join([*result, "};"])


def script(name):
    text = json.dumps(code(ROOT / "native/web" / f"{name}.js"))
    return f"static const char web_{name.replace('-', '_')}_script[] __attribute__((unused)) = {text};"


def consent_style():
    # The boxes that consent.js knows stay out of sight until it marks the page.
    text = (ROOT / "native/web/consent.js").read_text(encoding="ascii")
    boxes = re.findall(r'"([^"]+)"', re.search(r"const BOX = \[(.*?)\]\.join", text, re.S)[1])
    mark = re.search(r'const MARK = "([a-z-]+)"', text)[1]
    return f"html:not([{mark}]) :is({','.join(boxes)}){{opacity:0!important;pointer-events:none!important}}"


def icon_names(header=ICONS):
    return {name.lower() for name in re.findall(r"\bUI_ICON_(\w+),", header.read_text())}


if __name__ == "__main__":
    tools = json.loads((ROOT / "native/web/tools.json").read_text(encoding="utf-8"))
    print(compile_registry(tools, icon_names()))
    print(browser_sites())
    for name in ("focus", "youtube", "youtube-ads", "film", "code", "consent", "ahead"):
        print(script(name))
    print(f"static const char web_consent_style[] __attribute__((unused)) = {json.dumps(consent_style())};")
