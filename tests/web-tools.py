"""Offline checks for the native compiler of the shared Tool registry."""
from pathlib import Path
from runpy import run_path

generator = run_path("scripts/web-tools-header.py")
compile_registry = generator["compile_registry"]
tools, icons = generator["read_registry"](Path("simulator/web-tools.js").read_text(encoding="utf-8"))
chat, wiki, uber = tools[:3]
assert chat['id'] == 'whatsapp' and chat['origins'] == ['https://web.whatsapp.com']
assert chat['url'] == 'https://web.whatsapp.com/' and not chat.get('search')
assert uber['id'] == 'uber' and uber['url'] == 'https://m.uber.com/'
assert uber['origins'] == ['https://m.uber.com', 'https://auth.uber.com']
assert uber['keypad'] == {'navigation': 'focus'} and not uber.get('search')
header = compile_registry(tools, icons)
assert '.id = "wikipedia"' in header and '.icon = web_icon_book' in header
assert '.id = "uber", .name = "Uber", .icon = web_icon_car' in header
assert all(f'"{url}"' in header for url in [uber['url'], *uber['origins']])
assert '.search_key = HS_RIGHT' in header and 'web_icon_globe[42]' in header
assert all(f'"{url}"' in header for url in [wiki["url"], wiki["search"]["url"], *wiki["origins"]])
second = dict(wiki, id="reader", name="Reader", keypad={"navigation": "focus"})
del second["search"]
assert '.id = "reader"' in compile_registry([wiki, second], icons)


def reject(entries, atlas=icons):
    try:
        compile_registry(entries, atlas)
    except ValueError:
        return
    raise AssertionError(entries)


reject([wiki, wiki])
reject([dict(wiki, id="browser")])
reject([dict(wiki, id="offline")])
reject([dict(wiki, name="Browser")])
reject([dict(wiki, icon="missing")])
reject([wiki], dict(icons, book=icons["book"][:-1]))
reject([dict(wiki, keypad={"navigation": "pointer"})])
reject([dict(wiki, origins=["https://*.wikipedia.org"])])
reject([dict(wiki, search=dict(wiki["search"], url="https://example.org/"))])
for url in ("http://www.wikipedia.org/", "https://user@www.wikipedia.org/",
            "https://www.wikipedia.org.evil.example/", "https://www.wikipedia.org:443/"):
    reject([dict(wiki, url=url)])
print("OPENFLIP_WEB_REGISTRY_OK")
