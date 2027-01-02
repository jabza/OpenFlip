"""Offline checks for the native compiler of the web tool registry."""
import json
from pathlib import Path
import re
from runpy import run_path

generator = run_path("scripts/web-tools-header.py")
compile_registry, icons = generator["compile_registry"], generator["icon_names"]()
tools = json.loads(Path("native/web/tools.json").read_text(encoding="utf-8"))
by_id = {tool["id"]: tool for tool in tools}
wiki, uber, maps, youtube, trains = (by_id[key] for key in ("wikipedia", "uber", "maps", "youtube", "trains"))
assert uber["url"] == "https://m.uber.com/go"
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
for here in ("https://en.wikipedia.org/wiki/{text}", "https://en.wikipedia.org/wiki/{lat}{tolat}", "https://example.org/{lat}{lon}{text}"):
    reject([dict(near, actions=[dict(near["actions"][0], here=here)])])
# One that always starts somewhere has the start in its only address, and may show both places first.
trip = {"shape": "field", "ask": "place", "label": "Where to", "url": "https://en.wikipedia.org/{lat},{lon},{from},{to}", "go": "See rides"}
assert '.go = "See rides", .start = true }' in compile_registry([dict(near, actions=[trip])], icons)
for values in ({"here": trip["url"]}, {"url": "https://en.wikipedia.org/{to}"}, {"ask": "near"}, {"ask": "words", "url": "https://en.wikipedia.org/{text}"}, {"go": ""}):
    reject([dict(near, actions=[dict(trip, **values)])])
reject([dict(near, location=False, actions=[trip])])
# What an address takes has to be what its action asks for, and the phone has every language.
for url in ("{to}", "{lat}", "{words}", "{text"):
    reject([changed(url="https://en.wikipedia.org/wiki/" + url)])
reject([changed(url="https://{text}.wikipedia.org/")])
reject([dict(wiki, origins=[o for o in wiki["origins"] if "//pl." not in o])])
# A field can also just take words.
reject([dict(youtube, actions=[dict(youtube["actions"][0], shape="row")])])
reject([dict(youtube, actions=[dict(youtube["actions"][0], url="https://m.youtube.com/results?search_query={to}")])])
# Only words can be left out of what the start screen offers again.
claude = by_id["claude"]
assert '.url = "https://claude.ai/new?q={text}", .once = true }' in header
reject([dict(claude, actions=[claude["actions"][0], dict(claude["actions"][1], once=True)])])
reject([dict(claude, actions=[dict(claude["actions"][0], once=False)])])
# The field is first, and ways are last. They need somebody to ask for a place.
field, walk, around = maps["actions"][1], maps["actions"][4], maps["actions"][2]
assert field["shape"] == "field" and walk["shape"] == "way" and around["ask"] == "near"
compile_registry([dict(maps, actions=[maps["actions"][0], field, around, walk])], icons)
for actions in ([maps["actions"][0], around, field, walk], [maps["actions"][0], field, around], [maps["actions"][0], walk],
                [field, around, walk], [maps["actions"][0], field, field, walk], [maps["actions"][0], dict(field, shape="row"), walk],
                [maps["actions"][0], field, dict(walk, ask="near")]):
    reject([dict(maps, actions=actions)])
# A journey there and back has its own address. Tickets are on the phone and have none.
way, kept = trains["actions"][:2]
assert way["ask"] == "train" and kept["ask"] == "tickets" and '.ask = WEB_TICKETS, .label = "Tickets" }' in header
for bad in ({key: way[key] for key in way if key != "back"}, dict(way, back=way["url"]), dict(way, url=way["back"]),
            dict(way, url=way["url"] + "{text}"), dict(way, back="https://example.org/" + way["back"].partition(".com/")[2])):
    reject([dict(trains, actions=[bad, kept])])
reject([dict(trains, actions=[way, dict(kept, url=trains["url"])])])
reject([dict(maps, actions=[dict(maps["actions"][0], back=maps["url"]), *maps["actions"][1:]])])
reject([])
reject([wiki, wiki])
for key, value in (("id", "browser"), ("id", "offline"), ("id", "Wiki"), ("name", "Browser"), ("zoom", 20),
                   ("zoom", "75"), ("media", "yes"), ("direct", True),
                   ("actions", []), ("actions", wiki["actions"][::-1]),
                   ("origins", ["https://*.wikipedia.org"]), ("origins", ["http://www.wikipedia.org"])):
    reject([dict(wiki, **{key: value})])
reject([wiki], icons - {"wikipedia"})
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
# A page that opens while somebody chooses, and where it can go on to. Both are on one site.
assert '.ahead = "https://m.uber.com/go/home", .leads = "https://m.uber.com/go/product-selection"' in header
reject([dict(uber, leads="https://auth.uber.com/v2/")])
reject([dict(uber, ahead="https://example.org/")])
# Where somebody signs in, on one of the tool's sites, and what for
assert '.login = "https://m.uber.com/go/login-redirect/?previousPathname=",' in header and header.count(".account = true") == 5
reject([dict(uber, login="https://example.org/?next=")])
assert header.count(".plain = ") == 2
reject([dict(uber, plain="https://example.org/go/")])
reject([{key: value for key, value in uber.items() if key != "login"}])
reject([dict(wiki, login="https://www.wikipedia.org/?next=")])
reject([dict(uber, actions=[dict(uber["actions"][0], account=False)])])
# What fits a site to the phone goes to the tools that have the site, and no file is for nobody.
fits = generator["fits"]
assert list(fits(["https://www.wikipedia.org", "https://en.wikipedia.org"])) == ["wikipedia.org"] and not fits(["https://notwikipedia.org"])
style, script = fits(uber["origins"])["m.uber.com"][1:]
assert "{ display: none !important; }" in style and "/*" not in style and "HTMLScriptElement" in script and not re.search(r"(^|\s)//", script)
# Browser takes every style, but nothing that is only for a tool: no script, and not what the phone's own screens replace.
in_browser, in_tools = generator["browser_sites"](), {site for tool in tools for site in fits(tool["origins"])}
for site in generator["fitted"]():
    part = generator["part"]
    assert site in in_tools or not part(site, ".js") + part(site, ".tool.css"), site
    assert not part(site, ".css") or f'"https://*.{site}/*", NULL}},\n      .style = {json.dumps(part(site, ".css"))}' in in_browser, site
    assert not part(site, ".tool.css") or part(site, ".tool.css") in fits([f"https://{site}"])[site][1].replace('\\"', '"'), site
assert ".script" not in in_browser and "ytm-chip-cloud-renderer" not in in_browser and "ytm-pivot-bar-renderer" in in_browser
# One list names the cookie boxes, in the script. The style that hides them comes from it.
assert re.fullmatch(r"html:not\(\[data-[a-z-]+\]\) :is\(#onetrust-consent-sdk,.+,consent-banner\)\{opacity:0!important;pointer-events:none!important\}", generator["consent_style"]())
print("OPENFLIP_WEB_REGISTRY_OK")
