"""Offline checks for the native compiler of the web tool registry."""
import json
from pathlib import Path
import re
from runpy import run_path

generator = run_path("scripts/web-tools-header.py")
compile_registry, icons = generator["compile_registry"], generator["icon_names"]()
tools = json.loads(Path("native/web/tools.json").read_text(encoding="utf-8"))
by_id = {tool["id"]: tool for tool in tools}
wiki, uber = (by_id[key] for key in ("wikipedia", "uber"))
# Google signs in on its own address, and sets its cookies on two more before it goes back to the mail.
assert by_id["gmail"]["direct"] and {"https://mail.google.com", "https://accounts.google.com", "https://accounts.youtube.com",
                                     "https://accounts.google.co.uk"} <= set(by_id["gmail"]["origins"])
assert uber["url"] == "https://m.uber.com/"
header = compile_registry(tools, icons)
assert '.id = "uber", .name = "Uber", .icon = UI_ICON_UBER' in header
for tool in tools:
    assert all(f'"{url}"' in header for url in [tool["url"], *tool["origins"]])
    assert all(f'.label = "{action["label"]}"' in header for action in tool["actions"])
assert "globalThis.openflip" in generator["script"]("focus") and "\\n//" not in generator["script"]("focus")


def reject(entries, atlas=icons):
    try:
        compile_registry(entries, atlas)
    except ValueError:
        return
    raise AssertionError(entries)


def changed(position=0, **values):
    actions = [dict(a, **values) if i == position else a for i, a in enumerate(wiki["actions"])]
    return dict(wiki, actions=actions)


compile_registry([wiki, dict(wiki, id="reader", name="Reader")], icons)
# Only a tool that may know the place can start there.
near = dict(wiki, location=True, actions=[dict(wiki["actions"][0], here="https://en.wikipedia.org/wiki/@{lat},{lon},{text}")])
assert ".location = true" in compile_registry([near], icons) and "@{lat},{lon},{text}" in compile_registry([near], icons)
reject([dict(near, location=False)])
for here in ("https://en.wikipedia.org/wiki/{text}", "https://en.wikipedia.org/wiki/{lat}{lon}", "https://en.wikipedia.org/wiki/{lat}{text}", "https://example.org/{lat}{lon}{text}"):
    reject([dict(near, actions=[dict(near["actions"][0], here=here)])])
reject([])
reject([wiki, wiki])
for key, value in (("id", "browser"), ("id", "offline"), ("id", "Wiki"), ("name", "Browser"), ("zoom", 20),
                   ("zoom", "75"), ("media", "yes"), ("direct", True),
                   ("actions", []), ("actions", wiki["actions"][:2]), ("actions", wiki["actions"][::-1]),
                   ("origins", ["https://*.wikipedia.org"]), ("origins", ["http://www.wikipedia.org"])):
    reject([dict(wiki, **{key: value})])
reject([wiki], icons - {"search"})
reject([changed(icon="missing")])
reject([changed(label="Two\nlines")])
reject([changed(parameter="a&b")])
reject([changed(url="https://example.org/")])
reject([changed(url="https://en.wikipedia.org/../x")])
reject([changed(shape="circle")])
reject([changed(script="alert(1)")])
for url in ("http://www.wikipedia.org/", "https://user@www.wikipedia.org/",
            "https://www.wikipedia.org.evil.example/", "https://www.wikipedia.org:443/"):
    reject([dict(wiki, url=url)])
# One list names the cookie boxes, in the script. The style that hides them comes from it.
assert re.fullmatch(r"html:not\(\[data-[a-z-]+\]\) :is\(#onetrust-consent-sdk,.+,consent-banner\)\{opacity:0!important;pointer-events:none!important\}", generator["consent_style"]())
print("OPENFLIP_WEB_REGISTRY_OK")
