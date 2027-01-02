"""What the ad blocker's table blocks and what it leaves alone, without a browser.

    python3 tests/web/blocklist.py            a small list of our own
    python3 tests/web/blocklist.py TABLE      also some well known names in the real table"""
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
script = runpy.run_path(str(ROOT / "scripts/web-blocklist.py"))
compile_lists, OWN = script["compile_lists"], script["OWN"]
IMAGE, STYLE, FRAME, OTHER = 1, 2, 4, 8

LIST = r"""
[Adblock Plus 2.0]
! A comment
||ads.example^
||cdn.example^$third-party
||sub.ads.example^
tracker.example
||shop.example/pixel/*^id=
||video.example/ad.$script
@@||ads.example/needed.js$script
@@||tracker.example^$domain=friend.example|other.example
||only.example^$domain=news.example|~sport.news.example
||pictures.example^$image
||frames.example^$subdocument
||sounds.example^$media
||windows.example^$popup
||bad.example^$all
/banner/*/728x90.
&adunit=
-sponsor.js|
|https://start.example/x
||www.wild.*/count?
||must.example^$important
@@||must.example^
||gone.example^
||gone.example^$badfilter
||own.example^$1p
||cookies.example/a$csp=script-src 'none'
news.example##.advert
news.example,~quiet.news.example##div[id^="banner,1"]
search.*###promoted
old.news.example#@#.advert
other.example#@#.nowhere
news.example##+js(set-cookie, cookie_analytics, false)
news.example,other.example##+js(trusted-set-cookie, choice, '{"needed":true,"marketing":false}', 1year)
news.example##+js(set-local-storage-item, cookie_notice_seen, 1)
news.example##+js(set-cookie, cookies_accepted, true)
news.example##+js(set-cookie, consent, all)
news.example##+js(trusted-set-cookie, choice, '{"needed":true,"marketing":true}')
news.example##+js(trusted-set-cookie, subscription, PREMIUM)
news.example##+js(trusted-set-cookie, euconsent-v2, CPt3fQAPt3fQACNAFAENDLCgAAAAAAAAACiQ)
news.example##+js(trusted-click-element, #no)
news.example##.story:has-text(Advert)
news.example##+js(set, ads, false)
news.example##^script:has-text(ads)
news.example##body:style(overflow: auto !important)
news.example##.a{color:red}
news.example##.dw.ec
##.everywhere
~news.example##.elsewhere
@@||plain.example^$elemhide
/^https?:\/\/[a-z]{9}\.example\//
!#if env_firefox
||firefox.example^
!#else
||phone.example^
!#endif
"""
CASES = [
    # blocked, site, kind, address
    (1, "a.test", OTHER, "https://ads.example/x.js"),
    (1, "a.test", OTHER, "https://deep.er.ads.example:8443/"),
    (1, "ads.example", OTHER, "https://ads.example/x.js"),
    (0, "a.test", OTHER, "https://badads.example/x.js"),
    (0, "a.test", OTHER, "https://ads.example.org/x.js"),
    (0, "a.test", OTHER, "https://a.test/?from=https://ads.example/"),
    (1, "a.test", OTHER, "https://cdn.example/x.js"),
    (0, "www.cdn.example", OTHER, "https://cdn.example/x.js"),
    (1, "a.test", OTHER, "https://tracker.example/"),
    (0, "www.friend.example", OTHER, "https://tracker.example/"),
    (1, "a.test", OTHER, "https://shop.example/pixel/7/go?id=3"),
    (1, "a.test", OTHER, "https://shop.example/pixel/7/go&id=3"),
    (0, "a.test", OTHER, "https://shop.example/pixel/7/gold=3"),
    (1, "a.test", OTHER, "https://video.example/ad.js"),
    (0, "a.test", IMAGE, "https://video.example/ad.png"),
    (0, "a.test", OTHER, "https://ads.example/needed.js"),
    (1, "www.news.example", OTHER, "https://only.example/"),
    (0, "sport.news.example", OTHER, "https://only.example/"),
    (0, "a.test", OTHER, "https://only.example/"),
    (1, "a.test", IMAGE, "https://pictures.example/"),
    (0, "a.test", OTHER, "https://pictures.example/"),
    (1, "a.test", FRAME, "https://frames.example/"),
    (0, "a.test", OTHER, "https://frames.example/"),
    (0, "a.test", OTHER, "https://sounds.example/"),
    (0, "a.test", FRAME, "https://windows.example/"),
    (1, "a.test", STYLE, "https://bad.example/"),
    (1, "a.test", IMAGE, "https://a.test/banner/big/728x90.png"),
    (0, "a.test", IMAGE, "https://a.test/banner/728x90.png"),
    (0, "a.test", IMAGE, "https://a.test/banners/big/728x90.png"),
    (1, "a.test", OTHER, "https://a.test/get?x=1&adunit=2"),
    (1, "a.test", OTHER, "https://a.test/top-sponsor.js"),
    (0, "a.test", OTHER, "https://a.test/top-sponsor.js?1"),
    (1, "a.test", OTHER, "https://start.example/x1"),
    (0, "a.test", OTHER, "https://a.test/https://start.example/x1"),
    (1, "a.test", OTHER, "https://www.wild.co.uk/count?1"),
    (1, "a.test", OTHER, "https://must.example/"),
    (0, "a.test", OTHER, "https://gone.example/"),
    (1, "own.example", OTHER, "https://own.example/"),
    (0, "a.test", OTHER, "https://own.example/"),
    (0, "a.test", OTHER, "https://cookies.example/a"),
    (0, "a.test", OTHER, "https://abcdefghi.example/"),
    (1, "a.test", OTHER, "https://phone.example/"),
    (0, "a.test", OTHER, "https://firefox.example/"),
    (0, "a.test", IMAGE, "data:image/png;base64,ads.example"),
    (0, "a.test", OTHER, "https:///"),
]
# What the site's own "no" leaves behind. Nothing that says yes, and nothing that can't be read.
NO = ['=["c","cookie_analytics","false"]', '=["c","choice","{\\"needed\\":true,\\"marketing\\":false}"]', '=["l","cookie_notice_seen","1"]']
BANNER, BODY = 'div[id^="banner,1"]', "body\toverflow: auto !important"
HIDES = {
    ("www.news.example", 8): [".advert", BANNER, BODY, *NO],
    ("quiet.news.example", 8): ["-" + BANNER, ".advert", BANNER, BODY, *NO],
    ("old.news.example", 8): ["-.advert", ".advert", BANNER, BODY, *NO],
    ("www.search.co.uk", 6): ["#promoted"],
    ("search.com", 4): ["#promoted"],
    ("research.com", 4): [],
    ("other.example", 8): [NO[1]],
    ("plain.example", 8): ["-*"],
}
REAL = [
    (1, "www.premierleague.com", OTHER, "https://geolocation.onetrust.com/cookieconsentpub/v1/geo/location"),
    (1, "www.example.com", OTHER, "https://consent.cookiebot.com/uc.js"),
    # What a site asks to keep robots out isn't a tracker to us.
    (0, "www.example.com", OTHER, "https://js.datadome.co/tags.js"),
    (0, "www.example.com", OTHER, "https://client.perimeterx.net/PXabc/main.min.js"),
    (0, "www.example.com", OTHER, "https://cdn.sift.com/s.js"),
    (0, "www.example.com", OTHER, "https://h.online-metrix.net/fp/tags.js?org_id=x"),
    (0, "www.thetrainline.com", OTHER, "https://www.thetrainline.com/akam/13/abc"),
    (1, "www.bbc.co.uk", OTHER, "https://securepubads.g.doubleclick.net/tag/js/gpt.js"),
    (1, "www.thetrainline.com", OTHER, "https://www.google-analytics.com/analytics.js"),
    (1, "www.independent.co.uk", OTHER, "https://ib.adnxs.com/ut/v3/prebid"),
    (0, "www.openstreetmap.org", IMAGE, "https://tile.openstreetmap.org/16/32744/21793.png"),
    (0, "m.uber.com", OTHER, "https://m.uber.com/go/graphql"),
    (0, "m.youtube.com", OTHER, "https://rr1---sn-aigl6nek.googlevideo.com/videoplayback?expire=1"),
    (0, "en.wikipedia.org", IMAGE, "https://upload.wikimedia.org/wikipedia/commons/a/a9/example.jpg"),
]

# What the lists would hide in a web tool, and must not.
KEPT = {("m.uber.com", 4): '[data-baseweb="toaster"]', ("auth.uber.com", 4): ".banner--bottom", ("claude.ai", 3): ".bottom-2"}
# The list against "Open in app" may only hide what is about an app, and nothing on the way into an account.
APP = [
    (1, "www.site.example##.open-in-app"), (1, 'site.example##a[href^="https://play.google.com/store/"]'), (1, "site.example##.downloadApp"),
    (1, "site.example##+js(set-cookie, app_banner_seen, 1)"), (1, "||site.example/js/smart-app-banner.js"), (1, "site.example#@#.app-banner"),
    (0, "site.example##.newsletter"), (0, "site.example##app-offers"), (0, "site.example###app > .box"), (0, "site.example##.happy"),
    (0, "site.example##.app-cookie-notice"), (0, "site.example##.app-sign-in"), (0, "site.example##.app-price-warning"),
    (0, "m.youtube.com##.mobile-topbar-header-sign-in-button"), (0, "accounts.google.com##.use-the-app"),
    (0, 'claude.ai##button[aria-label="Download the Claude app"]'), (0, "site.example##body:style(overflow: auto !important)"),
]
# "Open in app" on a phone that has no such app
GONE = {("www.reddit.com", 3): 'span[data-part="get-app-btn"]', ("m.imdb.com", 3): ".imdb-header__app-button"}

def owner(host):
    parts = host.split(".")
    return parts[-3:] if parts[-2:] == ["co", "uk"] else parts[-2:]


def ask(program, table, cases):
    lines = []
    for _, site, kind, url in cases:
        host = url.split("://")[-1].split("/")[0].split(":")[0]
        lines.append(f"{site} {kind} {int(owner(site) != owner(host))} {url.lower()}\n")
    answers = subprocess.run([program, table], input="".join(lines), text=True, stdout=subprocess.PIPE, check=True)
    for case, answer in zip(cases, answers.stdout.split(), strict=True):
        assert int(answer) == case[0], case


def styles(program, table, sites):
    questions = "".join(f"{site} 0 {ending} -\n" for site, ending in sites)
    answers = subprocess.run([program, table], input=questions, text=True, stdout=subprocess.PIPE, check=True).stdout.split("\n")
    return [list(filter(None, answer.split("\x1f"))) for answer in answers[:len(sites)]]


with tempfile.TemporaryDirectory(prefix="openflip-blocklist-") as tmp:
    program, table = Path(tmp, "blocklist-test"), Path(tmp, "blocklist")
    subprocess.run(["cc", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                    ROOT / "tests/web/blocklist.c", "-o", program], check=True)
    data, counts = compile_lists([LIST])
    table.write_bytes(data)
    assert counts == {"hosts": 5, "rules": 15, "styles": 11, "lost": 0}, counts
    ask(program, table, CASES)
    for site, wanted, answer in zip(HIDES, HIDES.values(), styles(program, table, HIDES), strict=True):
        assert sorted(answer) == sorted(wanted), (site, answer)
    for real in sys.argv[1:]:
        ask(program, real, REAL)
    for real in [table, *sys.argv[1:]]:
        if real == table:
            table.write_bytes(compile_lists(["".join(f"{site}##{kept}\n" for (site, _), kept in KEPT.items()), OWN])[0])
        for site, kept, answer in zip(KEPT, KEPT.values(), styles(program, real, KEPT), strict=True):
            assert "-" + kept in answer, (site, answer)
    banners = runpy.run_path(str(ROOT / "scripts/app-banners.py"))["shorten"]
    for stays, line in APP:
        assert (line in banners(line)) == stays, line
    rows = (ROOT / "native/web/app-banners.txt").read_text(encoding="ascii").splitlines()
    assert len(rows) > 2000 and set(rows[2:]) == set(banners("\n".join(rows[2:]))[1:])
    for real in sys.argv[1:]:
        for site, gone, answer in zip(GONE, GONE.values(), styles(program, real, GONE), strict=True):
            assert gone in answer, (site, answer)
print("OPENFLIP_BLOCKLIST_OK")
