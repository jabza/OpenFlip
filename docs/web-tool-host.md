# Web tools and the browser host

Uber, WhatsApp, Maps and the other web tools are two programs that share one screen. The shell draws the title, the front screen, menus, questions and typing with the same kit as every native tool. A page reaches down to the end of the screen. The softkeys do what they do everywhere, Back and Menu, so their names are not on it. A map needs more than those, so Maps keeps a bar with up to four keys: `-` and `+` on the softkeys, Menu on OK, and 5 for where the phone is. While a list of places lies over the map, OK opens one and the right softkey is the menu (`bar` in [tools.json](../native/web/tools.json)). [The host](../native/web/tool-host.c) runs WPE WebKit and only hands over pictures of the page. There is no mouse pointer.

The shell starts the host through a [systemd socket](../board/nokia-beatles/units/openflip-web.socket) when a web tool opens, and it ends with the tool. If the host crashes, hangs or runs out of memory, the shell says so and stays where it was.

## The tools

![The front screens of Uber, Trainline, NatWest, YouTube, Wikipedia and Browser in the Matrix theme](images/web-tools.png)

[tools.json](../native/web/tools.json) lists each tool: its icon, where it may go and what its front screen offers. [web-tools-header.py](../scripts/web-tools-header.py) checks the file and compiles it in. To add a tool, add an entry. It needs no code.

| Tool | Opens with | Notes |
| --- | --- | --- |
| WhatsApp | The chats | Links to a phone that already has WhatsApp. Back closes a chat first. |
| Uber | Trip, Food, Your trips, Food orders | `m.uber.com` and `ubereats.com`. Knows where the phone is. |
| Maps | The map around the phone | [OpenStreetMap](https://www.openstreetmap.org/). Its menu has Find a place, Nearby, Walk and Drive. Directions start where the phone is unless you type another place. It knows no traffic, trains or buses. |
| Trainline | Book, My tickets, Train times | |
| NatWest | Accounts, Pay, Statements, Cards, Mailbox | [Private](#a-bank). |
| YouTube | Search, Home, Following, History, Library | The mobile site. Video needs the [playback build](../webkit/README.md). The host tells YouTube's pages that it plays only H.264 up to 240p and 30 pictures a second ([youtube.js](../native/web/youtube.js)), which is what the phone's video decoder and screen can use. |
| Wikipedia | Search, Today, Random, Other languages | |
| Browser | Address or search, bookmarks | Any HTTPS site. Searches with DuckDuckGo. |

Every tool has its own cookies and storage. A tool goes only to the sites in its list. For a link to any other site it asks, and then opens it in Browser, which doesn't know the tool's sign-in.

## Moving around a page

[focus.js](../native/web/focus.js) moves a highlight between the things on a page that can be tapped. Up and Down go through the page and scroll when nothing else is near. Left and Right stay in their row. OK taps the highlighted thing, just as a finger would. Only what is visible and not covered counts, so the highlight stays inside a dialog until that closes. Bars that stay on the screen come after everything that scrolls.

The line at the top is the title of the page, or the tool's name on its own pages. A page writes its own title. So the address shows instead while a password field is in use, and always at the top of the menu.

On a map, 2, 4, 6 and 8 pull it along like a finger, and * and # turn a wheel over it. The script looks at what lies under the middle of the page. Something that takes every touch for itself (`touch-action: none`) counts as a map, unless something in front of it scrolls. 5 presses the map's own button for where the phone is. When the page is only a map, the arrows pull it too, and OK does what 5 does. Otherwise the arrows go to what is beside or on top of the map.

It replaces WebKit's own spatial navigation. That skips everything inside shadow trees, picks things that are covered, and crashed on the NatWest login page. The script is the same for every site and runs in a world of its own, so a page can't see or change it. Inside a frame from another site the arrow keys work as Tab.

| Key | On a page | In a text field |
| --- | --- | --- |
| Arrows | Move the highlight | Left and Right move the cursor, Up and Down leave the field |
| OK | Open, or start writing | Enter |
| 2, 4, 6, 8 | Scroll, or move a map | Letters. Hold for the number. |
| 5 | Where the phone is, on a map | Letters. Hold for the number. |
| Hold 2 or 8 | Top or end | The number |
| * and # | Smaller or larger, or zoom a map | Symbols, and small letters or capitals |
| Back | Close what is open, or the previous page. It ends a page that hangs | Delete |
| Left softkey | The same as Back. In Maps, zoom out | Done |
| Right softkey | In Maps, zoom in. Elsewhere the menu: reload, forward, block ads, bookmark, sign out and clear, close. While a film is on the page, **Full screen** and **Subtitles** come first. | Delete |

Typing uses the phone's own [editor](../native/ui.h). It sits in a bar under the page, and the page gets every letter as a keystroke. Passwords show as stars and stay out of the messages from the host. With word prediction on, a page gets each word once it is settled, and Up and Down choose another one meanwhile. Fields for names, addresses, numbers and passwords go without it, and so does a tool that forgets its page, such as the bank.

Keys may come faster than a page can follow. The host therefore passes them on one at a time, in order. A number key that follows OK waits until the tap has landed. If that opened a field, the key goes back to the shell, which knows its letter. An arrow key waits until the page has every letter typed before it.

A script of a page can run for many seconds, and nothing else happens in the page then. After two seconds without a reaction to a key the shell says "Page busy. Back ends it." Back then ends the browser and doesn't wait for the page. It also does that if the last Back got no answer within 0.7 seconds. End always goes Home.

## What a site learns about the phone

WebKit calls itself `like Android 4.4` on small screens and a Linux PC elsewhere. Google turns the first away as too old, and YouTube sends its large desktop page to the second. OpenFlip says what it is: `Mozilla/5.0 (Linux; armv7l) AppleWebKit/… Version/60.5 Mobile Safari/605.1.15`. `CHASSIS=handset` in [machine-info](../board/armv7/overlay/etc/machine-info) tells WebKit that it runs on a phone.

**WhatsApp is the exception.** It refuses any browser it doesn't know, so it gets the identity that WebKit itself has for that site on a PC (`compatible` in tools.json). On a phone WebKit adds `Mobile` to it, and WhatsApp then asks to update Safari. WhatsApp Web also has no layout for phones. A small [style sheet](../native/web/styles/whatsapp.css) shows one column at a time, and only the code or the number while this phone isn't linked. It hides and widens what WhatsApp draws, adds nothing, and works only on that address. This is no unofficial client. While the phone isn't linked, a [few lines of script](../native/web/whatsapp.js) open `/login/` instead of `/`. That page shows the same code. On a PC slowed down to about the phone's speed it was there after 12 seconds instead of 50, and it needs about a third less memory. If WhatsApp changes its page, the style may stop fitting. The page then shows as it is.

The host doesn't work around a site that asks for a captcha or refuses to sign in.

## A bank

A `private` tool keeps less. Leaving it ends the browser at once, instead of after 15 seconds. Behind a call, the lock or the closed lid it ends after 30 seconds. It may open only the bank's own addresses. A certificate error always ends the visit, with no way to continue. **Sign out and clear** in its menu removes what the site stored.

Nobody has signed in to NatWest in our tests, and no session or screenshot of one belongs in this repository. The login page opens and every control on it can be reached. NatWest may still refuse a browser it doesn't know.

## What they say to each other

[link.h](../native/web/link.h) describes every message. One packet on the sequential-packet socket is one message. The first is the tool's ID. After that the shell sends keys and short commands, such as an address or typed text. The host sends pictures of the page as RGB565, 240 × 292, 240 × 260 above a bar or 240 × 320 in full screen, and short texts: the address, the progress, the field in use, a question or an error.

Neither side trusts the other. The host checks each address against the tool again, and ends the session after a message that it doesn't know. The shell ignores pictures of any other size and text that is too long. The shell checks at most one frame that waits, so a busy page can't pile them up.

Each picture costs the processor about as much as a good deal of script, so the host asks WebKit for few. For a second and a half after a key, and while sound plays, there are up to 20 in a second. A page that loads gets four, and one that moves by itself gets five. A picture that is the same as the last one isn't sent. Scrolling goes there in one step instead of gliding.

## Films

WebKit paints every picture of a film together with the page, on the thread that also runs the page's script. YouTube's page keeps that thread busy for seconds on this phone, and its films stood still just as long. So a film takes [a way of its own](../native/web/film.h). WebKit leaves the video's box clear, a [GStreamer sink](../native/web/film-sink.c) in the web process scales each picture to that box and puts it into a file in memory, and the host lays it behind the page. The site's buttons, shades and subtitles look as they do when WebKit paints the film itself. [film.js](../native/web/film.js) tells where the box is.

Other builds of WebKit, such as Debian's, leave the box black and not clear. With them the host takes what is black for the film's place. Shades over the film are lost then, and letters look ragged over a bright picture.

On a PC, with a page whose script never leaves more than 20 ms free in 1.5 seconds, a film went from 3 to 20 pictures a second, which is all that the screen takes. A film that arrives in pieces, as on YouTube, got to 11: WebKit itself keeps only 0.2 seconds of it ready. With more it got to 20 too, so the host asks for up to 10 seconds with `WPE_MSE_QUEUE_SECONDS`. That setting and the clear box are in our WebKit and not yet in a build. Other builds ignore the setting. Both were tried in a copy of Debian's WebKit with the same steps patched in. [drive.py](../tests/web/film/drive.py) repeats these checks.

YouTube itself played on a PC without its GPU. At full speed it reached 19.6 pictures a second with and without all this. Held to 15% of one core it reached 14.3 instead of 12, still with Debian's WebKit. Nothing of this has run on the phone yet.

One film shows at a time, the one that started last. Other videos on the page stay black. In a file that isn't fed in pieces, WebKit doesn't learn the film's size, so a page that sets none gives it a wide box. Counted in an emulator, the phone's processor needs about 0.9 million instructions to scale a picture of 426 × 240 ([film-scale.c](../native/web/film-scale.c)), where GStreamer's own converter needs 5.4 million. Laying it over the page takes little beside that.

On a PC with gst-libav 1.28.10, such as Debian's, a jump within a film or a link with a start time often ends in an error ("Failed to send data for decoding"). That version throws away pictures that it has yet to decode. The phone's 1.24.13 doesn't, and came through the same pictures in an emulator. Look at this again before taking a newer one.

A site's own buttons on a film are made for a finger and hide while it runs. So **Full screen** and **Subtitles** are in the page's menu. In full screen OK stops the film or lets it go on, Left and Right jump 10 seconds, and the time shows at the top for a moment. Back leaves. A film that is wider than tall lies across the screen, 320 × 180 instead of 240 × 135, and the phone is turned with its keys to the right. The page is then 320 × 240, and the host turns the finished picture. The film gets the whole screen together with what the site lays over it, such as its own subtitles. YouTube's subtitles go through YouTube's player. Elsewhere the browser shows the ones that come with the film, if they have any, in the phone's language first. Full screen and its keys work with a film in a frame of another site too. YouTube works out a size for its subtitles that would be 5 dots high here, so the host makes them 17 dots, or 13 on the page.

YouTube gives a Short a size for larger screens, which cut a fifth of it off at the right. The host fits the whole film on the page. There Down goes to the next Short, Up to the one before, and OK stops the film or lets it go on. Right leads to the heart, the comments and the other buttons beside the film, Left to its name and channel, and the other arrow back. YouTube moves the films itself when it gets a real arrow key, so the host hands it that.

On a PC with YouTube itself, full screen, the subtitles and the menu work, with 20 pictures a second. A jump ended the film with "An error occurred": GStreamer's wrapper of FFmpeg throws away pictures that it still decodes. Our WebKit mends that from `df83bb77` on. The phone's own decoder has another wrapper, without this fault. The larger subtitles have only been tried on a page built like YouTube's (`cases.html?case=caption`), and nothing of this on the phone.

The host uses all this only if it finds the plugin `libgstopenflipfilm.so`. [web-pc.py](../scripts/web-pc.py) builds it for the PC, and [web-layer.sh](../scripts/web-layer.sh) for a phone image with `WPE_PLAYBACK=1`. No phone image with it has been made yet.

The host refuses downloads, file choosers, pop-up windows, HTTP logins and permissions such as camera and notifications.

## Ads and trackers

Every web tool and Browser leave out ads, trackers and known malware, by the lists of [uBlock Origin](https://github.com/gorhill/uBlock): EasyList, EasyPrivacy, its own filters and URLhaus. **Block ads** in the page's menu turns that off or on for the site, and the page loads again. The choice is kept with the tool's other data, and goes with **Clear**.

uBlock Origin itself doesn't run in WPE, and its script would cost more than this phone has. So [web-blocklist.py](../scripts/web-blocklist.py) turns the lists into one table of 2.3 MB while the browser is built. [blocker.c](../native/web/blocker.c), a small library in the page's own process, looks up [each request](../native/web/blocklist.h) there before it leaves. A lookup takes about 4 microseconds on a PC. The page itself is never blocked, only what it loads.

Of 2,653 requests that 15 sites made, the table blocks 966. Brave's [adblock-rust](https://github.com/brave/adblock-rust), with the same lists, decided the same for every one of them. On a PC held to a quarter of one core for 75 seconds:

| The Independent's front page | With ads | Without |
| --- | --- | --- |
| Requests | 258 | 84 |
| Memory of the whole browser at its peak | 422 MiB | 199 MiB |

The phone allows a page 320 MiB and some compressed memory beside that. Trainline has fewer trackers: 70 requests and 321 MiB became 56 and 290.

Some ads come from the site itself, or leave an empty box behind. The table also holds what the lists hide on single sites, and the host gives the page a style sheet with that when it opens. What they hide on every site stays out: 14,000 rules for each page would cost more than the boxes do. So a box with the word "Advertisement" can remain.

YouTube names a film and its ads in one answer from one server. [A few lines of script](../native/web/youtube-ads.js) take the ads out of it before the player sees them. This hasn't been tried with a real film yet, and YouTube may notice one day. Otherwise uBlock Origin's changes to scripts inside pages are left out.

The lists come from Debian's package, pinned in the script, and get newer when the pin does.

### Cookies

A site that asks about cookies gets a no. [consent.js](../native/web/consent.js) runs beside each page and presses "Reject all", or whatever the site calls it, in the phone's eight languages. Where the no is only in the settings, it opens them, turns everything off and saves. A line that only wants an OK is hidden. The boxes of the services that most sites use stay out of sight until that is done, for 8 seconds at most.

It never presses a yes, and nothing that costs money. So "accept or subscribe", as some newspapers ask, stays for the owner. It also leaves alone what only looks alike, such as a call to decline or terms to agree to. [The test](../tests/web/consent.cjs) has an example of each. A few sites take only a real press, such as nu.nl, and keep their box too.

**Block ads** switches this as well. The answer is one of the site's cookies, and goes with **Clear**.

## Where the phone is

A tool with `location` in tools.json may know where the phone is: Maps and Uber. In Browser a site asks first, with **Share your location?** on the phone's own screen, and the answer counts for that site until Browser ends. Every other tool refuses.

The shell asks [the platform](../native/platform.h) for the place and passes it on while such a page is on the screen: every five seconds, if it is at most a minute old and ten metres from the last one. The receiver is off at all other times. A page hears "not found" after 20 seconds.

Maps opens at the last place that the phone knew. An action's second address, `here`, has `{lat}` and `{lon}` for that and `{text}` for what was typed. If the phone had no place, or turns out to be more than 300 metres away, the map opens again there, unless a key was pressed in the meantime.

## Service

- The unit runs as its own user without capabilities. WebKit's process sandbox stays on. The host refuses to start as root, with an inspector, or with the sandbox switched off.
- `StateDirectory` and `CacheDirectory` are private and hold one folder per tool. Without them no online tool starts.
- Nothing that a page shows, no address and no console message goes to a log.
- [Browser memory](browser-memory.md) has the limits and how long a hidden page stays.

## Tests

```sh
make test                          # registry, host messages and rules, ad table, keypad highlight
python3 -B tests/web/tool-probe.py # the offline form's client
python3 -B tests/web/keypad.py     # key, tap and text events, with the WPE headers
```

`openflip-shell --self-test` checks the shell's side against a pretend host: opening, typing, questions, calls, the lid, crashes and timeouts.

[The host on a PC](../webkit/README.md#run-the-host-on-a-pc) opens real sites without a phone. In the ARM guest, `bash scripts/web-qemu.sh offline` opens a local form, types 19 and presses its button. The form adds 23 with WebAssembly and turns green for 42. The [saved Wikipedia page](../scripts/portal-snapshot.py) checks a large page without a network.
