# Web tools and the browser host

Uber, Maps and the other web tools are two programs that share one screen. The shell draws the title, the start screen, menus, questions and typing with the same kit as every native tool. A page reaches down to the end of the screen. The right softkey is the menu there and the left one goes to the page's main button, so their names are not on it. A map uses them for its zoom, so Maps keeps a bar that says so: `-` and `+` on the softkeys, and Places on OK. 5 moves it to where the phone is. Beside the steps of a way, OK shows one on the map and the right softkey is the menu (`bar` in [tools.json](../native/web/tools.json)). [The host](../native/web/tool-host.c) runs WPE WebKit and only hands over pictures of the page. Keys move a highlight. [A pointer](#the-pointer) is there for the few things that want to be dragged.

The shell starts the host through a [systemd socket](../board/nokia-beatles/units/openflip-web.socket) when a web tool opens, and it ends with the tool. If the host crashes, hangs or runs out of memory, the shell says so and stays where it was.

## The tools

[tools.json](../native/web/tools.json) lists each tool: its icon, where it may go and what its start screen offers. [web-tools-header.py](../scripts/web-tools-header.py) checks the file and compiles it in. To add a tool, add an entry. It needs no code. What fits a site to this screen has a [file of its own](#a-page-that-fits).

| Tool | Opens with | Notes |
| --- | --- | --- |
| Uber | Where to, Home, Work, the last two places, Your trips. Before all that, Sign in | Rides only, on `m.uber.com/go`. [The phone asks where from and where to](#where-from-and-where-to), and the site opens with both filled in. |
| Maps | The map around the phone | [OpenStreetMap](https://www.openstreetmap.org/). It opens where the phone was last, finds the phone by itself and [goes there](#where-the-phone-is). OK opens its start screen: Find a place, Home, Work, the last two places, Nearby, Map. A place has a page with Show on map, Walk there, Drive there and Uber there. Ways start where the phone is, or where you say if it doesn't know. Nearby can look around another place as well. It knows no traffic, trains or buses. |
| Trains | The journey that goes on, Where to, the last journeys, Tickets, Your account | [Southern's ticket site](https://ticket.southernrailway.com/), for trains in all of Great Britain. [Below](#trains-and-tickets). |
| Wikipedia | Search articles, the last four, Today, Random | In the phone's language. |
| YouTube | Search videos, the last four searches, Following, Watch later, History. Sign in in place of those three | Searching and watching need no account. [Its own style](#youtube). |
| Claude | Ask Claude, Chats, Claude Code, Projects | `claude.ai` with your own account. Everything runs at Anthropic. [What to know](#claude). |
| Browser | Address or search, bookmarks | Any HTTPS site. Searches with DuckDuckGo. |

Every tool has its own cookies and storage. A tool goes only to the sites in its list. For a link to any other site it asks, and then opens it in Browser, which doesn't know the tool's sign-in.

## Start screens

What a tool needs first is asked on the phone's own screens, so its page opens on the result and not on a search form. The first row is the field. Your own rows follow, and the highlight starts on the first of them. Any letter key starts typing in the field. Back from a page returns to the start screen, and Back from there leaves the tool.

[places.c](../native/tools/places.c) keeps Home, Work and the last six places once for every tool. A row that says Set asks for the place. Options changes or removes one, and **Sign out and clear** also takes the last places or articles. Nothing of this leaves the phone.

An action in tools.json says what it asks for (`ask`): a `place`, what is `near`, an `article`, `words` or a `train`. `tickets` opens the phone's own list. Words come back on the start screen for next time, unless the action says `once`. [tool.h](../native/web/tool.h) lists the marks that its address may hold for the answer, such as `{tolat}`. A `way` is a row on the page of a place. An address with `{lat}`, `{lon}` or `{from}` in it starts somewhere, and the phone asks for that if it can't tell where it is. With `go`, a screen shows both places first. [address.h](../native/web/address.h) fills an address in, and encodes everything that comes from outside.

### Trains and tickets

![Choosing a station, the journey, its travellers, the saved tickets, a ticket's code and its details](images/trains.png)

Every train company sells the tickets of all the others, at the same price. Trains opens Southern's site for that, because its address can hold the whole journey, it charges no booking fee and it takes PayPal. It also let this browser in without a check. Trainline, which this tool used before, wanted a slider dragged first, and several other companies' sites turned our computer away.

**Where to** asks for everything that Southern's own form does, and its page opens on the trains. [trains.c](../native/tools/trains.c) has the station, the date and time, the way back, and who travels with which railcard. The first station that you choose stays as the start. Journeys you looked for are on the start screen, and one of them opens with today's date. The railcard and the number of travellers stay until you change them.

The 2,594 stations are [in the phone](../native/stations-gb.h), busiest first, so choosing one needs no network. [stations.py](../scripts/stations.py) makes them from the Office of Rail and Road's table, which comes out once a year. "London (any station)" is there as well.

OK on a price takes that train. Left of the price is what the journey is like, with platforms and stops, and right of it are the other fares. Then you choose how to get the ticket, and pay. An **eTicket** comes by mail as a PDF file. Southern has none for a journey across London or with a Travelcard. Those you collect at a machine.

**PayPal** is chosen when the page for paying opens, because Southern then asks for no email address and no card number. PayPal opens [over the page](#a-window-over-the-page), and the eTicket goes to the address of your PayPal account. OK on the card takes that instead.

Nothing of this buys anything. You press the buttons that do, on Southern's and PayPal's own pages.

#### The ticket

**Tickets** lists the PDF files on the phone and the card that have a code in them, the next journey first. A ticket that comes by mail gets there with **Save** in [Mail's viewer](media.md#use-it).

OK shows one the way a phone's wallet does: from where to where and when, and under that the code, in sharp squares as wide as the screen and at full light for up to five minutes. Down shows the rest: coach and seat, who it is for, the kind of ticket, the route, each train, and the ticket's number. Left and Right go to the next ticket in the file, such as the way back. A file that has a way there and a way back is in the list once for each. The left softkey opens the **PDF** itself on that page, for anybody who wants to see the real thing. All of it works without a network.

[openflip-media](media.md#codes) finds the code and the words on the page, and [ticket.c](../native/tools/ticket.c) reads the journey out of those. What it doesn't find isn't shown. A file with a code that isn't such an eTicket shows the code below the file's own name.

#### The journey

The right softkey **Live** on a ticket follows its trains: the platform, how late it is, why, every stop with its time, and the change to the next train. An hour before a ticket's train leaves it begins by itself. Until you arrive it is a [live notice](interface-design.md#live-notices), and the first row of Trains' start screen. The phone lights up and names it when the platform is known or changes, when the train gets late or is cancelled, before you get off, and if you would miss the next train. OK shows the other trains on the same way, and OK on one of them follows that one instead.

The times come from [National Rail's feed](https://raildata.org.uk), Live Arrival and Departure Boards, which covers Great Britain. It wants a key, and every owner needs one of their own, because a key in this repository would be everybody's. It is free:

1. On a computer, sign up at [raildata.org.uk](https://raildata.org.uk/registerPartner) and subscribe to **Live Arrival and Departure Boards**. Live Departure Board alone isn't enough, since its key knows nothing of arrivals. National Rail says that the approval takes up to three working days.
2. Put the Consumer key into a text file on the phone or its memory card.
3. Choose that file under **Live**. You can type the key there too.

The key stays on the phone, and **Sign out and clear** in Trains removes it. Without one the ticket, and the times that are on it, work as before.

[track.c](../native/tools/track.c) asks every 30 seconds while the journey is open, every minute from a quarter of an hour before a train leaves or arrives, and else every two and a half minutes. In your pocket the phone sleeps in between. It wakes 30, 15, 8 and 3 minutes before each departure and arrival, and waits up to 20 seconds for an answer. It can't know of a change before it wakes for the next one of those, so look at the boards in the station as well.

If National Rail refuses the key, the notice says so once. From there the clock has to do, and the phone asks again when you open the journey. With any other trouble of the feed or the network it keeps asking, and shows what it last knew.

None of this has met the real feed, since that needs somebody's key. Its address and the name of the product are the ones that other open programs use. The tests answer with trains that are made up, in the form that National Rail documents.

### Looking something up

[lookup.c](../native/tools/lookup.c) draws the question and the answers. The shell has no network access of its own. It asks [openflip-find](../native/find/service.c) through a socket, and systemd starts one for each question, as a user of its own that can do nothing else ([unit](../board/nokia-beatles/units/openflip-find@.service)). It asks with curl, reads the JSON, sends back a few short lines and ends.

| Question | Who answers | What they get |
| --- | --- | --- |
| A place, what is near, the address here | [Nominatim](https://operations.osmfoundation.org/policies/nominatim/) of OpenStreetMap | The words, the language and where the phone is. For a place by name only the region, to about 10 km. |
| An article | Wikipedia in the phone's language | The words |
| The trains between two stations | [National Rail](#the-journey) | The two stations, the time and the owner's key |

Nominatim allows one question a second and none while you are still typing, so a search starts only when you press OK. Its data is © OpenStreetMap contributors, and the page of a place says so. [The test](../tests/find.py) has a curl of its own and checks every kind of question, broken answers and no connection.

### Opened before you choose

A page for a ride needs most of its time for code that is the same for every ride. So while the highlight rests on a row, for 0.6 seconds, the shell has the host open the page that is probably next, out of sight. For a row without a question that is its own page. For Where to, Home and Work it is the page that the tool names in `ahead`.

If that is the page you choose, it is there at once. If it is another one of the same site that begins as `leads` says, [ahead.js](../native/web/ahead.js) has the open page go on to it, the way its own links do. A page that doesn't follow within a second is loaded as usual. Nobody hears of an early page that fails, and it never takes the place of one that you have open. The site learns that its first page was opened a little before you press OK.

| On a PC, from OK to | Before | Now |
| --- | --- | --- |
| the first picture of the rides | 3.3 s | 0.1 s |
| all rides | 3.4 s | 1 s |
| Uber's sign-in form | 2 s | 0.1 s |

With only 0.8 seconds on the start screen the rides take 1.8 to 2.3 seconds. Times on the phone are still to be measured. [ahead.h](../native/web/ahead.h) has the rules, and [its test](../tests/web/tool-host.c) plays them without WebKit.

### Where from and where to

Uber needs a start before it looks for rides. Without one its page shows grey lines and "Loading" for ever. So a place that you choose leads to a screen of the phone's own first, with From, To and See rides. From is where the phone is, and its street once OpenStreetMap has told that. If the phone can't tell where it is, it asks: a name, Home, Work or one of the last places. The same list comes with OK on From. The right softkey swaps the two. Next to To stands how far it is, in the colour of a warning above 300 km, because a place of the same name in another country looks right otherwise.

While you look at this screen the rides load behind it. In the PC lab, with made-up prices, they were on the screen 0.3 seconds after See rides. Back on the rides comes here again. OK returns to the same rides, and after a change it gets others.

Names are looked for around you first: where the phone was last, else Home or another place of yours, else the city of the phone's time zone. So "Kings Cross station" is the one in London. Without that the first answer was in Houston. A result that is far away says its country.

### When a page has nothing to show

Some pages come and still lack what they are for, like a list of rides without rides. The script of a site says so with the attribute `data-openflip-empty` on `<html>`. It holds a title and, on a second line, more words, or nothing if the site gives no reason. The host passes it on as message `n`, and the phone shows it with **Try again**. Back leads to the two places. Uber's script does this at once when Uber says what is wrong, and after 30 seconds without a ride or a word.

### Signing in to Uber

Without an account Uber shows no prices and no rides. So while nobody is signed in, the start screen has **Sign in** as its first choice, and that page is the early one. A place goes there first too: `login` in tools.json is the address that Uber's own pages use for it, and it takes where to go on to. An action marked `account` needs that, and a row with the mark only shows once somebody is signed in. A place that you choose before you sign in is still the ride that you see afterwards. Every page of Uber says whether somebody is signed in. [Its script](../native/web/sites/m.uber.com.js) passes that on, the host sends it to the shell as message `i`, and the row goes or comes back. **Sign out and clear** brings it back as well.

Somebody who comes to the form from the list of rides first gets a check by Cloudflare, "Performing security verification". It found nothing wrong with the phone. It ended by itself, but took 2.5 minutes there, under a text that looks like a refusal. On a PC the form came without the check each time when it was the first page of Uber to open, and with it each time after another one. That is why signing in comes first. Uber decides this and can change it any day, so the check has a place in the browser too:

- The host knows such a page by its header `cf-mitigated: challenge`. A line at the foot of the screen says what is going on and counts the time. The page stays in view, as it may want a box ticked, and its headings are smaller so that the box fits.
- The check starts over with every page that opens. So a place that you choose meanwhile waits until it is through.
- Once passed, Cloudflare leaves the browser alone for a good while.

Nothing here answers the check for you or hides from it.

### While a ride goes on

Once a ride is booked, its state is a [live notice](interface-design.md#live-notices): in Notices, on Home, on the lock and on the front screen. The phone lights up and sounds when a driver is found, when the car is there, when the ride begins and when it is cancelled.

The page stays open for that, out of sight, also with the phone closed and the tool left. Uber then opens on it, and the start screen has the ride as its first choice. The phone doesn't go to standby meanwhile, which costs battery. Another web tool needs the browser for itself. The ride's page waits until you leave that, and the notice says since when it knows nothing new. If the browser ends out of sight, the page opens again after a minute, at most until the notice is an hour old. **Hide** in Notices ends the page with the notice. The ride itself goes on.

The script of the site sets the attribute `data-openflip-live` on `<html>` each time the site has answered, also if nothing changed:

```
coming 4
AB12 CDE · Grey Toyota Prius
```

The stage is `search`, `coming`, `here`, `riding`, `done` or `cancelled`, then the minutes or -1. The second line is what to show: the car, or where it goes. An empty attribute means that there is no ride: if it had not begun yet, the phone says that it was cancelled. None at all means that the page doesn't know. The host passes it on as message `l`, and [ride.h](../native/web/ride.h) has the phone's words for it. The page that set it last is the one that the phone returns to.

Uber's own code asks for the state every four seconds, and only while somebody sees the page. [The script](../native/web/sites/m.uber.com.js) reads those answers. While a ride goes on and the page is out of sight, it says for a moment every 15 seconds that the page is seen, so Uber's code asks once. In the PC lab, with a made-up ride, an answer came every 16 seconds that way, and no picture was drawn. Without a ride the page sleeps as before.

## A page that fits

[sites](../native/web/sites) has a style, a script or both for a site, in files with the site's name: `m.uber.com.css` is for that host and `wikipedia.org.css` for every host that ends in it. They go to the tools that list the site. Browser takes every style too, so a site looks the same there as in its tool. What only makes sense next to the phone's own screens is in a file of its own, such as `m.youtube.com.tool.css`, and stays with the tool: YouTube's search is left out there, but Browser needs it. Browser gets no script. **Site layouts** in Settings, Display turns all the styles off. An open page then loads again the way the site made it, and the tools keep their scripts.

A script runs in the page itself, before the page's own. It has to leave the page as it was if it doesn't find what it looks for, because sites change.

| Page | What is different |
| --- | --- |
| [Rides](../native/web/sites/m.uber.com.css) | [A lighter map](#ubers-map) with two rides below it, and five on the screen once you go down. The highlight starts on the ride that Uber suggests. Once you choose one, it goes to the button that asks for it. A second OK within 0.8 seconds does nothing there, so nobody orders a ride by pressing twice. |
| [A ride on its way](../native/web/sites/m.uber.com.css) | The map with the car, when it comes, its number, the driver, and the buttons to write and to call are all on one screen. The way, the price and Cancel trip come below. |
| [Trains](../native/web/sites/ticket.southernrailway.com.css) | Four on the screen, where one fitted, each with its times, price, length and changes, and the cheapest in yellow. A train is one step for the highlight, which [starts on the first price](../native/web/sites/ticket.southernrailway.com.js). [In the tool](../native/web/sites/ticket.southernrailway.com.tool.css) what the phone has asked for already is left out. |
| Ways to get the ticket, and paying | All ways on one screen. What you pay for, PayPal, the card and the button to pay fit on the next one. Back leads to the trains, where Southern has its own form in between. |
| [Signing in](../native/web/sites/auth.uber.com.css) | The form and all ways to sign in fit on one screen, also the code to scan with another phone. |
| [Maps](../native/web/sites/www.openstreetmap.org.css) | The list of places above the map, and a way with its next steps. On the map, buttons to zoom, for the kind of map, for what its colours mean and for where the phone is. [In the tool](../native/web/sites/www.openstreetmap.org.tool.css) the phone has the search and the zoom, so the bar at the top and the other buttons go. |
| [YouTube](../native/web/sites/m.youtube.com.css) | See below. |
| [Wikipedia](../native/web/sites/wikipedia.org.css), [Browser's search](../native/web/sites/html.duckduckgo.com.css) | See [reading](#reading). |

A style can also say how the keys treat a part of the page, with the property `--openflip-keys`. `none` is for what isn't worth a stop, such as a second link to the same page. `read` is for [running text](#reading).

A script of a site can also say what comes after a tap, or where the highlight starts, with the attribute `data-keypad-next` on that thing.

### Uber's map

Uber draws the ground of its map in 3D, with 1.4 MB of code for it. [The page for rides took twice the memory](browser-memory.md#uber) with it. So that one file is never fetched. The site's script gives the page small parts with the same numbers instead: the ground is pictures from OpenStreetMap, shown in greys, and the way is a line on them. Where the cars are, which way they face, the places and what of the map to show are still Uber's own code.

While you choose a ride the map has the way, the cars near you and how soon one can be there. The names of the two places are left out, because you have just said them and they covered half of it. Once a ride is booked the map has your car, how far it is, and where it goes next.

The script also turns on Uber's newer way to show a ride, which some people already get: the map follows the car and comes closer as it does. And it asks for reduced motion, so the car moves with each answer and doesn't glide. On a PC half a minute of a ride took 1.2 seconds of processor time that way and 5.6 with the gliding car.

OpenStreetMap learns which part of the map the phone shows, as it does in Maps. Should Uber number its files anew, the script finds nothing to replace, and the code loads as Uber made it. If Uber's page wants something from the map that the small parts don't have, it loads once more with Uber's own code, for that file and that day. The map then has no ground, because tools have no WebGL. The list, the prices and the state of the ride don't need it.

[The test](../tests/web/uber.cjs) draws the parts with a stand-in for Uber's page. No real ride was ordered for this, so how the car moves on a real one is still to be seen.

### YouTube

YouTube's page for phones shows one result and a bit on this screen, and under a film its buttons and comments. Here five results fit, each with a small picture, its title, whose it is and how old. A film stands at the top, and below it are its title and what to see next. OK on the title shows what the maker wrote, and hides it again. Shorts, comments, chapters, the films that lie over the end of another, and YouTube's own bars are left out. With an account there are also Subscribe and the menu with Save and Like.

YouTube sends each list and each film as one answer, and its own script draws everything in there. So [the script](../native/web/sites/m.youtube.com.js) takes out what isn't shown before YouTube's sees it, rather than hide it afterwards. The pictures of the rows are the smallest that YouTube has. On a PC the browser took 229 MiB at its peak for a search and a film, where Browser took 297 with the same pages.

In Browser the rows are as small, and what YouTube sends stays. Its two bars took a quarter of the screen all the time. They are at the top of the page now and scroll away with it.

The start page opens while you still type, and YouTube then goes on to the results without loading again. On a PC they were there 1.5 seconds after OK.

Google shows its form to sign in. Nobody has signed in there with this browser yet, and Google may refuse it. YouTube sometimes answers "Video unavailable" to a computer in a data centre, in Browser as well. That was so for about half of the films in the tests.

### Claude

Anthropic lets [only its own site and apps](https://code.claude.com/docs/en/legal-and-compliance) use a Claude plan. So this tool is that site, without a style or script of ours yet. **Ask Claude** hands your question to a new chat, and the start screen doesn't keep it. Claude Code and Projects are its sessions in the cloud.

Cloudflare checks the browser before the site opens, [as with Uber](#signing-in-to-uber). On a PC it passed by itself in three of five tries, and wanted a box ticked in the other two. The page to sign in then opens, and the keys reach all of it. Nobody has signed in with this browser yet, so these are open until somebody does on the phone:

- how long the check takes there, and whether the chats fit in memory
- whether the question arrives in the field. Anthropic [describes that](https://claude.com/docs/desktop/deep-links) for its desktop app only, and for [Claude Code](https://code.claude.com/docs/en/web-quickstart#pre-fill-sessions) on the web
- how the chats and sessions look at this size

Sign in with your email address. Claude sends a link, and [shows a code](https://support.claude.com/en/articles/13189465-log-in-to-your-claude-account) to type on the phone if you open that link on another device. Google's and Apple's buttons want [a window of their own](#a-window-over-the-page), which weren't tried since there is one.

Files and photos can't be added, since the host opens no file chooser. Nothing tells you that Claude has finished while the page is closed.

## Moving around a page

[focus.js](../native/web/focus.js) moves a highlight between the things on a page that can be tapped. Up and Down go through the page and scroll when nothing else is near. Left and Right stay in their row. OK taps the highlighted thing, just as a finger would. Only what is visible and not covered counts, so the highlight stays inside a dialog until that closes. Bars that stay on the screen come after everything that scrolls.

When a key scrolls, what has the highlight keeps it for as long as it can be seen. Then the highlight goes on to what is nearest, so there is always something for OK to open. If the page itself moves it away, because something above it came in or the page drew itself anew, it comes back.

The page moves there smoothly. WebKit jumps at once and draws one picture for it. The shell finds out from this picture and the one before how far the page went ([glide.h](../native/web/glide.h)), and moves both past the screen as one strip, 31 times a second, the most that this screen can show. The first step comes as fast as the jump would, and all is there after 0.3 seconds. No key waits for that, and keys in a row become one movement. A bar that stays on the screen stays. A map moves in the same way. When a page changes so much that the two pictures have nothing in common, the new one is simply there. The same goes for everything that no key scrolled: on Uber's sign-in the highlight went from one button to the next, and the two looked as if they had changed places. The shell needs 460 KB of memory for it.

Until then WebKit drew each of up to five steps. On the phone they came 40 to 60 ms apart, and the first one 140 ms after the key. On a PC all 81 scrolls on Wikipedia, BBC News, YouTube and three more sites went smoothly, also with a key every 45 ms. Nobody has measured it on the phone yet.

The line at the top is the title of the page, or the tool's name on its own pages. A page writes its own title. So the address shows instead while a password field is in use, and always at the top of the menu.

On a map, 2, 4, 6 and 8 pull it along like a finger, and * and # turn a wheel over it. The script looks at what lies under the middle of the page. Something that takes every touch for itself (`touch-action: none`) counts as a map, unless something in front of it scrolls. 5 presses the map's own button for where the phone is. When the page is only a map, the arrows pull it too, and OK does what 5 does. Otherwise the arrows go to what is beside or on top of the map.

It replaces WebKit's own spatial navigation. That skips everything inside shadow trees, picks things that are covered, and crashed on a bank's login page. The script is the same for every site and runs in a world of its own, so a page can't see or change it. Inside a frame from another site the arrow keys work as Tab.

| Key | On a page | In a text field |
| --- | --- | --- |
| Arrows | Move the highlight | Left and Right move the cursor, Up and Down leave the field |
| OK | Open, or start writing | Enter |
| 2, 4, 6, 8 | Scroll by less than half a screen, or move a map | Letters. Hold for the number. |
| 5 | Where the phone is, on a map | Letters. Hold for the number. |
| Hold 2 or 8 | Top or end | The number |
| * and # | Smaller or larger, or zoom a map | Symbols, and small letters or capitals |
| Back | The previous page. It ends a page that hangs | Delete |
| Left softkey | To the button that stays at the foot of the page, such as "Add to order", and back to where you were. On a page without one it is Back. In Maps, zoom out | Done |
| Right softkey | In Maps, zoom in. Elsewhere the menu: reload, forward, block ads, bookmark, sign out and clear, close. While a film is on the page, **Full screen** and **Subtitles** come first. | Delete |

Typing uses the phone's own [editor](../native/ui.h). It sits in a bar under the page, and the page gets every letter as a keystroke. Passwords show as stars and stay out of the messages from the host. With word prediction on, a page gets each word once it is settled, and Up and Down choose another one meanwhile. Fields for names, addresses, numbers and passwords go without it.

Keys may come faster than a page can follow. The host therefore passes them on one at a time, in order. A number key that follows OK waits until the tap has landed. If that opened a field, the key goes back to the shell, which knows its letter. An arrow key waits until the page has every letter typed before it.

A script of a page can run for many seconds, and nothing else happens in the page then. After two seconds without a reaction to a key the shell says "Page busy. Back ends it." Back then ends the browser and doesn't wait for the page. It also does that if the last Back got no answer within 0.7 seconds. End always goes Home.

### Reading

An article has a link in every line, and Down went to each of them: 60 presses for seven screens of Wikipedia's article on Linux. So in running text Up and Down turn a page, 85 % of what shows between the bars, and Left and Right go through the links, also over the edge of the screen. A paragraph counts as such with 200 letters outside its links, on any site. Only the innermost block counts, so a list of results or comments is still a list. Headings, buttons and short lines still take Up and Down. Seven screens of that article are eight presses now. Left and Right scroll only as far as the next link needs, with a fifth of the screen after it. When the page turns, the highlight comes along to the nearest link, and the next arrow starts from there.

A key looks at every link of a page. With the 3,900 of a long article that took 100 ms on a PC slowed down ten times. So the script remembers for five seconds what was more than three screens away, and a key takes 33 ms there.

Wikipedia and Browser's search have a style for this screen. An article shows no numbers of footnotes, and the pictures in the box about a city or a person fit. They were cut off at the right edge. A search starts with its first result, without advertising, and each result is one stop instead of three. The search page's own style came from a second server, and the page stayed white until it was there. It is left out now, and so are the small pictures: one request instead of ten. A wide table moves sideways with 4 and 6.

### The pointer

Some things only work by dragging. A map has [keys for that](#moving-around-a-page). For anything else, such as a slider, the page's menu has **Pointer**. It also comes up by itself when the highlight gets to the check with which DataDome asks whether a person is there. PayPal sometimes shows one.

| Key | With the pointer |
| --- | --- |
| Arrows | Move it, and drag what it holds. It goes 2 pixels first and faster while you hold the key |
| Left softkey | Hold on, and later let go |
| OK | Press |
| Right softkey, Back | Put it away. Another page does that too |

It's the same finger that pulls a map and taps what the highlight is on. It also works inside a frame of another site. Only your keys move it.

### Addresses for email

In a web tool, an empty field for an email address starts with the one you last typed in such a field of any tool. Before the first time it is that of your first account in [Mail](mail.md). The tool's page gets it when a field opens within four seconds after you press OK. Writing there at once replaces it. **Sign out and clear** forgets the last one.

Browser never fills one in and keeps none. A page there could open a field by itself after you press OK on something else, and learn your address.

### A window over the page

A shop opens PayPal in a window and talks with it until you have paid. So a page may open one, with a key that you pressed. It fills the screen, and the page goes on below it, out of sight.

- Its title is the site's real address, such as `paypal.com`, and not what the page calls itself. That's where you type a password. A long address loses its beginning, as its end says who owns it. The same goes for the address over a password field on any page.
- The page below can't reach into it. What the host's own scripts find down there, such as a cookie box to press or a film to lay over the page, is thrown away. So are its questions and its fields. WebKit doesn't say which page a script's message is from, so each message carries a name that the host compares with the page in front. Only a [ride](#while-a-ride-goes-on) still tells its state from below.
- It goes where the page may go: anywhere with HTTPS in Browser, and to the tool's own sites in a tool. So a tool whose site takes PayPal lists PayPal's addresses too.
- Back goes back in the window once you have moved on in it. Else it closes it, which a shop takes as "cancelled". The shop closes it too when it's done, and then its page is back where it was. So does a new address, or a window that can't load.
- There is one at a time. A link or a window that comes from inside goes on in the same one. Other links for a new window still open in the page itself.
- It shares the page's process, cookies and limits. Nothing of it is written to the log, and its page is gone when it closes. What stays are PayPal's cookies, until you clear them.

Tried on a PC with PayPal's own kit and its test shop, up to the sign-in: nobody signed in or paid. The shop's page took 48 MB, and 155 MB with PayPal's in front. Afterwards WebKit keeps most of that for the next page. **Not yet tried on the phone.**

A frame as low as a button, which is how PayPal's button or a field for a card's number comes, is pressed as a whole with OK. Before, its content could only be reached with one more Down.

## What a site learns about the phone

A site sees what any WebKit on a Linux phone shows it, and nothing that is only OpenFlip's:

| What | What it says |
| --- | --- |
| The browser's name | WebKit's own for a phone, unchanged: `Mozilla/5.0 (Linux; like Android 4.4) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/60.5 Mobile Safari/605.1.15`. `CHASSIS=handset` in [machine-info](../board/armv7/overlay/etc/machine-info) tells WebKit that it runs on a phone. WebKit uses another name for a few sites that it knows to turn this one away, as it does everywhere. Uber's rides get a name with `X11; Linux armv7l` in the brackets, see below. |
| The language | The one in Settings, and English after it. English is `en-GB`, or `en-US` if the clock shows an American city. |
| The time zone | The city of the clock, as `Europe/London`. So times on a page are those of the phone. |
| The screen | 320 x 427, which is this screen in a page's own pixels. |

For a while the host sent a name of its own with `armv7l` in it, and we know of no other browser that does. With WebKit's name for a PC, YouTube and Bing send their large pages, and Facebook and PayPal an error. That was 50 addresses, each asked once with all three names from a PC in January 2027. Google's search and sign-in page opened with the phone's name. The time zone was always UTC before, the language American English, and the screen 240 x 292 although the page itself is 320 wide.

Uber reads "Android 4.4" in that name and sends the page for browsers of 2013. That is 11 MB of script instead of 7, and on a PC it took 30 MB more at its peak. The sign-in also leaves out **Log in with QR code** then, because it takes the phone for the one that scans. So the pages under `m.uber.com/go/`, and where they lead, get the name that WebKit has on any other Linux, with "Mobile" in it as before. Of 24 sites asked with both names in January 2027, only YouTube and Netflix made another difference, and YouTube sent its page for large screens to the other one. So everybody else gets WebKit's own.

The host doesn't work around a site that asks for a captcha or refuses to sign in. You answer a captcha yourself, with [the pointer](#the-pointer) if something has to be dragged.

## What they say to each other

[link.h](../native/web/link.h) describes every message. One packet on the sequential-packet socket is one message. The first is the tool's ID, with the phone's time zone, the language and whether sites keep their own layout. After that the shell sends keys and short commands, such as an address or typed text. The host sends pictures of the page as RGB565, 240 × 292, 240 × 260 above a bar or 240 × 320 in full screen, and short texts: the address, the progress, the field in use, a question or an error.

Neither side trusts the other. The host checks each address against the tool again, and ends the session after a message that it doesn't know. The shell ignores pictures of any other size and text that is too long. The shell checks at most one frame that waits, so a busy page can't pile them up.

Each picture costs the processor about as much as a good deal of script, so the host asks WebKit for few. For a second and a half after a key, and while sound plays, there are up to 20 in a second. A page that loads gets four, and one that moves by itself gets five. A picture that is the same as the last one isn't sent. WebKit's own smooth scrolling is off, and so is its scrollbar, which faded in and out for 20 pictures after each scroll. The [highlight's script](#moving-around-a-page) glides in a few steps instead.

## Films

YouTube and Browser play films. That needs the [playback build](../webkit/README.md). The host tells YouTube's pages that it plays only H.264 up to 240p and 30 pictures a second ([youtube.js](../native/web/youtube.js)), which is what the phone's video decoder and screen can use.

WebKit paints every picture of a film together with the page, on the thread that also runs the page's script. YouTube's page keeps that thread busy for seconds on this phone, and its films stood still just as long. So a film takes [a way of its own](../native/web/film.h). WebKit leaves the video's box clear, a [GStreamer sink](../native/web/film-sink.c) in the web process scales each picture to that box and puts it into a file in memory, and the host lays it behind the page. The site's buttons, shades and subtitles look as they do when WebKit paints the film itself. [film.js](../native/web/film.js) tells where the box is.

Other builds of WebKit, such as Debian's, leave the box black and not clear. With them the host takes what is black for the film's place. Shades over the film are lost then, and letters look ragged over a bright picture.

On a PC, with a page whose script never leaves more than 20 ms free in 1.5 seconds, a film went from 3 to 20 pictures a second, which is all that the screen takes. A film that arrives in pieces, as on YouTube, got to 11: WebKit itself keeps only 0.2 seconds of it ready. With more it got to 20 too, so the host asks for up to 10 seconds with `WPE_MSE_QUEUE_SECONDS`. That setting and the clear box are in our WebKit and not yet in a build. Other builds ignore the setting. Both were tried in a copy of Debian's WebKit with the same steps patched in. [drive.py](../tests/web/film/drive.py) repeats these checks.

YouTube itself played on a PC without its GPU. At full speed it reached 19.6 pictures a second with and without all this. Held to 15% of one core it reached 14.3 instead of 12, still with Debian's WebKit. Nothing of this has run on the phone yet.

One film shows at a time, the one that started last. Other videos on the page stay black. In a file that isn't fed in pieces, WebKit doesn't learn the film's size, so a page that sets none gives it a wide box. Counted in an emulator, the phone's processor needs about 0.9 million instructions to scale a picture of 426 × 240 ([film-scale.c](../native/web/film-scale.c)), where GStreamer's own converter needs 5.4 million. Laying it over the page takes little beside that.

On a PC with gst-libav 1.28.10, such as Debian's, a jump within a film or a link with a start time often ends in an error ("Failed to send data for decoding"). That version throws away pictures that it has yet to decode. The phone's 1.24.13 doesn't, and came through the same pictures in an emulator. Look at this again before taking a newer one.

A site's own buttons on a film are made for a finger and hide while it runs. So the keys work the film. The top left key shows it on the full screen and back, and the first film says so for four seconds. On the page, OK stops a film or lets it go on if the film or nothing is highlighted. **Full screen** and **Subtitles** are in the page's menu too. In full screen OK stops the film or lets it go on, Left and Right jump 10 seconds, and the time shows at the top for a moment. Back leaves. A film that is wider than tall lies across the screen, 320 × 180 instead of 240 × 135, and the phone is turned with its keys to the right. The page is then 320 × 240, and the host turns the finished picture. The film gets the whole screen together with what the site lays over it, such as its own subtitles. The browser shows the subtitles that come with the film, if it has any, in the phone's language first. YouTube draws its own, so its script answers for them. Full screen and its keys work with a film in a frame of another site too. Subtitles are 17 dots high there, and 13 on the page.

On a PC, full screen, the subtitles and the menu work with a large video site, with 20 pictures a second. A jump ended the film there with an error: GStreamer's wrapper of FFmpeg throws away pictures that it still decodes. Our WebKit mends that from `df83bb77` on. The phone's own decoder has another wrapper, without this fault. None of this has been tried on the phone.

The host uses all this only if it finds the plugin `libgstopenflipfilm.so`. [web-pc.py](../scripts/web-pc.py) builds it for the PC, and [web-layer.sh](../scripts/web-layer.sh) for a phone image with `WPE_PLAYBACK=1`. No phone image with it has been made yet.

The host refuses file choosers, windows that nobody asked for, HTTP logins and permissions such as camera and notifications.

## Files from a website

![Browser asks before it downloads a file, shows how much is there, and Files opens it](images/download.png)

A link to a file asks first, with its name, size and site. Then the page shows how much is there, and [Files](media.md) opens it. The right softkey saves it there, and Back returns to the website. Without that the file is gone once Files closes. The left softkey cancels the download. It goes on with the lid closed, and End stops it.

- A file is what WebKit can't show, what the site says is to be kept, a PDF, and what a page's own script made. Those with an ending that [Files doesn't know](media.md#what-it-opens), such as programs, aren't offered.
- One comes at a time. After Back at the question, a page can't ask again until the next key. A frame within a page, such as an advertisement, can only ask within ten seconds of a key.
- The host needs room for the file twice and 32 MB beside that. It looks before it asks and while the file comes, and says so if there isn't enough.
- The name is the site's. Folders in it, letters that nobody sees and those that turn a line around are taken out, and the ending of its type is added if it has none that says what it is.

The shell can't read the host's folder, and the host can't write to the shell's. So the host keeps what comes in its cache ([download.h](../native/web/download.h)) and sends the finished file as an open descriptor, the only one that the shell ever accepts. The shell makes its own copy on a thread, and the host's is deleted at once.

On a PC with Debian's WebKit 2.54.6, a small website of our own gave a PDF, a Word file, a photo, a song, a table made by a script, a program, one that claimed the largest size there is, one that broke off and one that took nine seconds, with Cancel, with the lid closed, from a window, and from a page that asks again and again. A PDF from w3.org came too, and one from a page of our own inside Trains. None of this has been tried on the phone.

## Ads and trackers

Every web tool and Browser leave out ads, trackers and known malware, by the lists of [uBlock Origin](https://github.com/gorhill/uBlock): EasyList, EasyPrivacy, its own filters and URLhaus. **Block ads** in the page's menu turns that off or on for the site, and the page loads again. The choice is kept with the tool's other data, and goes with **Clear**.

uBlock Origin itself doesn't run in WPE, and its script would cost more than this phone has. So [web-blocklist.py](../scripts/web-blocklist.py) turns the lists into one table of 3 MB while the browser is built. [blocker.c](../native/web/blocker.c), a small library in the page's own process, looks up [each request](../native/web/blocklist.h) there before it leaves. A lookup takes about 4 microseconds on a PC. The page itself is never blocked, only what it loads.

Of 2,653 requests that 15 sites made, the table blocks 966. Brave's [adblock-rust](https://github.com/brave/adblock-rust), with the same lists, decided the same for every one of them. On a PC held to a quarter of one core for 75 seconds:

| The Independent's front page | With ads | Without |
| --- | --- | --- |
| Requests | 258 | 84 |
| Memory of the whole browser at its peak | 422 MiB | 199 MiB |

The phone allows a page 320 MiB and some compressed memory beside that. Trainline's site, which the phone's trains came from then, has fewer trackers: 70 requests and 321 MiB became 56 and 290.

Some ads come from the site itself, or leave an empty box behind. The table also holds what the lists hide on single sites, and the host gives the page a style sheet with that when it opens. What they hide on every site stays out: 14,000 rules for each page would cost more than the boxes do. So a box with the word "Advertisement" can remain.

YouTube names a film and its ads in one answer from one server. [A few lines of script](../native/web/youtube-ads.js) take the ads out of it before the player sees them. This hasn't been tried with a real film yet, and YouTube may notice one day. Otherwise uBlock Origin's changes to scripts inside pages are left out.

The lists come from Debian's package, pinned in the script, and get newer when the pin does.

A site may ask a firm such as DataDome or Sift whether a robot or a thief is at the other end. EasyPrivacy counts those as trackers, and a browser that leaves them out gets no answer to the site. Then the site refuses the sign-in or the payment. So they are the one exception that we make to the lists.

### Cookies

Most questions about cookies never appear. The blocker's table also holds two public lists against them, the EasyList Cookie List and uBlock's own. They leave out the script that would ask, or hide its box. For 2,000 sites they also know what the site's own "no" leaves behind, a cookie or an entry in its storage. The host puts that there before the page starts, so the site has its answer already. Only a clear no counts: what says yes, pretends a subscription or can't be read stays out. The lists aren't in Debian's package, so [a shortened copy](../native/web/cookie-notices.txt) is kept here. [cookie-notices.py](../scripts/cookie-notices.py) renews it.

A site that sees a phone asks you to use its app, and this phone has no place for one. A third list in the table, AdGuard's against such banners, leaves those out. With it, Reddit's **Open App**, IMDb's **Use app** and the bar on top of Booking.com are gone. [app-banners.py](../scripts/app-banners.py) makes its [shortened copy](../native/web/app-banners.txt) and is strict. The full list would also take YouTube's **Sign in** away. So a line only stays if it names an app, and says nothing of a sign-in, cookies, a price or a warning. Claude and the sign-in pages of Google, Apple and Uber get no such line at all.

A site that still asks gets a no. [consent.js](../native/web/consent.js) runs beside each page and presses "Reject all", or whatever the site calls it, in the phone's eight languages. It finds the box by its name or by its place over the page. If the site puts the box back, the script says no again, a few times at most. Where the no is only in the settings, it opens them, turns everything off and saves. A line that only wants an OK is hidden. If the button ignores a script, the host presses it once the way OK does. The boxes of the services that most sites use stay out of sight until that is done, for 8 seconds at most.

YouTube asks a new visitor on a page of its own, before anything else. A new profile starts with its "no", the cookie that **Reject all** there leaves behind.

It never presses a yes, and nothing that costs money. So "accept or subscribe", as some newspapers ask, stays for the owner. It also leaves alone what only looks alike, such as a call to decline or terms to agree to. [The test](../tests/web/consent.cjs) has an example of each.

Of 131 sites that are common in Britain and its neighbours, 70 let a PC of ours in on 2 January 2027, seen as 320 pixels wide. Before these lists, the script had to press a button on 34 of them, three times a wrong one, and four more kept their question. Now it presses on six, and only the newspapers' "accept or pay" stays. This was Chromium with our script and table, and eight of the sites in our own browser on a PC.

**Block ads** switches this as well. The answer is one of the site's cookies, and goes with **Clear**.

## QR codes

A QR code on a page fills the screen once it comes into view, 240 dots wide, because a reader can't make out a small one. So does an Aztec code, as on train tickets. [code.js](../native/web/code.js) reads its dots and draws them anew, dark on white with a margin, so it has hard edges whatever the site did to it. If the site changes the code, the large one follows. If the site takes it away, as after a sign-in, the page comes back.

Back, OK or an arrow gives the page back, and the code doesn't jump up again on that page. It is then a stop for the arrows, and OK on it makes it large again. The screen stays on meanwhile, as with a film in full screen. A film that fills the screen keeps it, and a code found meanwhile waits.

Looking for codes doesn't hold up the keys. A thousand pixels of each picture are enough to pass over most photos, and there is a pause after every picture.

A picture from another server can't be read. It is enlarged as it is, if its name says that it is a code. Codes made of table cells, codes inside frames and barcodes with lines stay as the site shows them.

## Where the phone is

A tool with `location` in tools.json may know where the phone is: Maps and Uber. In Browser a site asks first, with **Share your location?** on the phone's own screen, and the answer counts for that site until Browser ends. Every other tool refuses.

The shell asks [the platform](../native/platform.h) for the place and passes it on while such a page is on the screen: every two seconds, if it is at most a minute old, and ten metres from the last one or twice as sure. Nothing looks for the place at other times. A page hears "not found" after 20 seconds.

**Maps goes there by itself.** The shell asks for the place as soon as you choose Maps, while the browser still starts. The map opens in the street where the phone is, or was last. As soon as the page hears of the place, [a script](../native/web/sites/www.openstreetmap.org.js) presses the map's own button for it, so the map moves there, shows the dot and the circle around it, and follows. It stays at a zoom where the streets have names. If you pull the map first, it stays with you, and 5 brings it back. After a minute or more behind something else it finds you anew. `node tests/web/maps.cjs` checks this with a small page that has the same button.

Maps opens at the last place that the phone knew. An action's second address, `here`, has `{lat}` and `{lon}` for that. If the phone had no place, or turns out to be more than 300 metres away, the map opens again there, unless a key was pressed in the meantime.

## What pages can use

The engine is WPE WebKit 2.54.6 with our changes ([which](../webkit/README.md)). A page that asked it for 145 things in an emulated phone, on 2 January 2027, found today's CSS and JavaScript, WebAssembly with SIMD, garbage collection and JSPI, workers, WebSockets, IndexedDB, WebP, SVG, web fonts, and films in H.264, VP9 and VP8 with AAC, Opus or MP3.

| Left out | Where |
| --- | --- |
| Camera, microphone and calls, passkeys, payment, gamepads, VR, speech | The engine is built without them |
| DRM films, AV1, HEVC, Web Audio, recording, AVIF and JPEG XL | The same |
| WebGL, WebGPU, PDF, spell check, hyphenation, inspector, remote control, profilers | The same |
| Service workers, push, notifications, the opener policy | [Each costs a process](browser-memory.md) |
| Pages that a site wants fetched before you open them | Data and memory for what may never be opened |
| Reports of clicks on ads, pop-ups by themselves, reading the clipboard | The host refuses them |
| WebKit's own gliding, and keeping the last page in memory | The host, as both cost more than they bring. After a key it [glides by itself](#moving-around-a-page) in a few steps |

Shared workers, a site's own speed measurements and a layer for each scrolling box stay on. Without them Wikipedia, Google, YouTube and Uber needed as much work and memory as with them.

## Service

- The unit runs as its own user without capabilities. WebKit's process sandbox stays on. The host refuses to start as root, with an inspector, or with the sandbox switched off.
- `StateDirectory` and `CacheDirectory` are private and hold one folder per tool. Without them no online tool starts.
- In its cache folder a tool keeps what the page's process would otherwise work out at each opening: programs for the GPU (`gpu`, at most 4 MB) and the page's scripts in the form that WebKit runs (`scripts`, at most 48 MB, until the phone starts again). Only that tool's page can read or write them. Browser keeps no scripts, as many sites would share them.
- Nothing that a page shows, no address and no console message goes to a log.
- [Browser memory](browser-memory.md) has the limits and how long a hidden page stays.

## Tests

```sh
make test                          # registry, host messages and rules, ad table, keypad highlight, pages of sites
python3 -B tests/web/tool-probe.py # the offline form's client
python3 -B tests/web/keypad.py     # key, tap and text events, with the WPE headers
```

`openflip-shell --self-test` checks the shell's side against a pretend host: opening, typing, questions, calls, the lid, crashes and timeouts.

A site can go wrong in ways that only the phone shows, or only an account. [diary.js](../tests/web/diary.js) then writes down what the page does: script errors, requests with their path and status, and which parts are on it. It leaves out every text, every address after the `?`, and every number in a path. It is a file for a test and not part of the image. Without it the host prints nothing. As root:

```sh
mkdir -p /run/systemd/system/openflip-web@.service.d
cp diary.js /run/diary.js
printf '[Service]\nEnvironment=OPENFLIP_WEB_DIARY=/run/diary.js\nStandardError=journal\n' > /run/systemd/system/openflip-web@.service.d/diary.conf
systemctl daemon-reload    # from the next web tool that opens, until the phone restarts
journalctl -f -o cat | grep OPENFLIP_WEB_DIARY
```

[The host on a PC](../webkit/README.md#run-the-host-on-a-pc) opens real sites without a phone. In the ARM guest, `bash scripts/web-qemu.sh offline` opens a local form, types 19 and presses its button. The form adds 23 with WebAssembly and turns green for 42. The [saved Wikipedia page](../scripts/portal-snapshot.py) checks a large page without a network.

The real host opened Southern's site on a PC on 2 January 2027, by keys: from the address that the phone makes, through trains, journeys and ways to get the ticket to the page for paying. Addresses with a return, a railcard and a child opened the right trains too. Pay with PayPal led to its page to sign in four times out of five, and Back to Southern's again. Once PayPal first wanted a slider dragged to show that a person is there. This PC is in a data centre, which such checks trust less than a home or a phone. We left that slider alone, and dragged one on a page of our own with [the pointer](#the-pointer): in a frame of the same kind, in the real host. An earlier build had the pointer as well, with the same keys, and its owner answered a check with a slider with it on the phone. All processes together took 442 MB at their peak before PayPal and 505 MB with it. **Nobody signed in, paid or had a real ticket sent**, and paying by card wasn't tried. [Its test](../tests/web/trains.cjs) has the parts of those pages that our files rely on. The ticket's reader has only met made-up eTickets, and no gate has read a code from the screen yet. On the phone, booking is **not tested yet**, and neither is whether PayPal fits in its memory beside Southern.
