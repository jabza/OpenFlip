# Interface design

OpenFlip is a tool phone. It opens quickly, does one thing and gets out of the way. Inspirations are the Light Phone, Punkt, old Nokias, the Steam Deck and the Nintendo Switch.

Every native screen draws with the kit in [ui.h](../native/ui.h). A screen says what it shows. The kit decides fonts, colours, positions and icon styles, so a new theme needs no change in any tool. [Try the screens](development.md#interactive-simulator) in a browser.

## One grid

| Rows | Content |
| --- | --- |
| 0 to 27 | The screen's title on the left. Network, Wi-Fi and battery on the right. Home shows the OpenFlip mark. |
| 28 to 287 | The screen. Lists have large rows, and a bar at the side shows how far down you are. |
| 288 to 319 | What the left softkey, the centre key and the right softkey do. |

The outside display is 240 × 240 and has no softkeys. It shows the status bar, the time, one line with the newest notice, what plays, or a call.

## Keys mean the same everywhere

- **Centre** acts on the selection. Its label is always in the middle. In a list of things to do it says Choose, since the row already says what.
- **Back**, the phone's own key, always goes back. In a list, so does Left. Right opens.
- **Left softkey** is the second action of a screen, such as Change, Message or Today. Where there is none it says Back, so it is only empty during a call, on the first page of a new phone and when a timer rings. It never deletes. If Today or −1 min has just turned into Back, a second quick press does nothing.
- **The side button**, held for 0.7 seconds, switches the torch. It works on every screen, during a call, and with the phone locked or closed. A tap pauses the music of Spotify or Files, and plays it again within five minutes, with the phone open, closed or locked. Without music it only lights a dark screen, or the cover of the closed phone. The status bar shows a light while the torch is on.
- **The volume keys** are for all the phone plays, on every screen, with the phone locked or closed, and also while nothing plays. The first press shows the level, and the next ones change it. Held, they go on. They never change how loud the phone rings: that is only in Settings, Sound. In a call they change the call, and while something rings they silence it.
- **Left and Right, held**, go through what plays faster and faster: a song, a podcast or a video, in Spotify and in Files. A short press goes to another song, or a few seconds in something long.
- **Right softkey** has at most one extra action, such as New or Delete. New is always here. Where text or a number is typed it says Delete too, and takes the last letter away. It is a word on every page, never a sign.
- **A map** uses both softkeys for its zoom, shown as the signs − and +. Options, Keys lists the others.
- **End** goes Home from anywhere. It never deletes or sends. Held for three seconds it asks: Restart or Power off. The left softkey is Cancel there, and Back, End and the lid cancel too. That also works in front of the lock.
- **The envelope** opens Notices from Home and Tools. Messages that came in are there too. Inside a tool it does nothing, so that nothing unsaved is lost.
- **A letter** appears when its key goes down. Press the key again within half a second for its next letter. Any other key goes on at once, and so does Right.
- **Hold a digit** in a text field to turn the letter into the number. **#** changes between small letters and capitals, and nothing else.
- **Word prediction** takes one press for each letter in messages and the text fields of web pages. Settings, Keys turns it on. Up and Down choose another word, and any other key keeps the one that is underlined. The last choice is to spell it, and a word that was spelled or chosen once comes first from then on. Names, numbers, passwords and web addresses are always tapped.
- Nothing needs a double press or a hidden gesture.

## Home and Tools

Home is the time. Small signs at the left of the status bar say what is waiting, without a number: a missed call, a message, mail, a bell for anything else, or an update that is ready. They are absent when nothing is. The lock has them too, unless Settings, Lock turns them off. The front screen has a line at its end instead, with the newest notice and how many there are. With **Names outside** off it says "New message" and no name. Up, Left and Right open what the owner picks in Settings, Keys. The right softkey is Camera, or Music while music plays. That goes to Spotify, or to Files for a song of its own. Notices isn't in Tools: the envelope key opens it.

### Live notices

Something that goes on and ends by itself, such as a ride or a [train journey](web-tool-host.md#the-journey), is a live notice. It has a title, a line below it and a short figure at the right: "Driver coming", the number plate and "4 min". It changes by itself. Notices has all of them at the top, where OK opens the tool and the right softkey hides it. Clear all leaves them. Home, the lock and the front screen show one in two lines at the end: the one that told something last. On the front screen it takes the place of the newest notice, and the number stays. Settings, Lock turns it off there, together with the other notices. With **Names outside** off the front screen keeps the title and the figure, and leaves out the line with the plate or the destination.

Each tool has one at most. A tool calls `live_show` in [notices.h](../native/notices.h) with every word it gets, also if nothing changed, and `live_end` when it is over. With `tell` the phone lights up, sounds like a message and names it for five seconds on other screens. That is for news, such as a driver who has arrived, and not for another minute. After three minutes without a word the line says "Last known at 14:32" and the figure goes, and after an hour the notice goes too.

Tools is one flat list of names, in alphabetical order in the language that is set. It always starts at the top, and Up goes to its end. A digit goes to the next name that starts with one of its letters. Settings, Tools has a switch for each of them but Phone, Messages and Settings, so a phone shows only what its owner uses. One that is off still opens when something else needs it.

## Codes to scan

A QR code is as wide as the screen and covers the status bar, since a small one is hard to read for another phone (`ui_qr`). Two lines fit below it, such as the name and the password of the hotspot. What needs more words goes on the page before.

The camera that reads one fills the page between the bars, as in the Camera tool, without a frame. A code is read anywhere in the picture, so there is no spot to aim at.

## Lists

- Rows are words. An icon stands before them only where it says something that the words don't, such as which way a call went.
- The pin means where this phone is, and nothing else. Every page that asks for the place, looks for it or offers it has the pin: `UI_ICON_PIN` in a question or message, `UI_HERE` at the right of a row. Maps has a folded map.
- A name or title comes first, and the time at its right. What is below it is smaller and dim.
- The page of a person, a call or a light has that name as its title, then what there is to know, then what can be done.
- An empty list says so in two or three words. It doesn't say what would be there.

## Pictures and pages

- What is looked at gets the whole screen. The bars over a picture go after three seconds and come back with any key but Back. A page of a document begins without them, since reading needs the room, and its number shows in the corner for a moment when it changes. There only the left and the right softkey bring the bars, and the next press does what they say. The centre key and the arrows act at once.
- The centre key goes closer, and at the closest it goes back to the whole. Where the text can be laid out anew, its letters get larger instead. Back leaves the closer view first and then the picture. The arrows move what is closer than the screen, and otherwise go to the next one.
- In Files, pictures and videos are the one thing in a list that shows itself instead of words. They lie three in a row between the names, and a frame shows the chosen one. A small play sign tells a video from a picture.
- A video begins on its page, with its bars. The top left key enlarges it: a wide one lies across the whole screen on black, as in the browser, and only a line with the time comes over it after a key (`ui_over`).
- While something is opened, the last picture stays. "Opening" only appears when that takes longer.
- [Other tools](media.md#for-other-tools) show a file in the same way, and there the right softkey is Save instead of Options.

## Mail

- The inbox is the first page, and everything else is behind Folders. A dot stands before an unread mail, since the chosen row is bold as well.
- A mail is one page: who, when, its files, then the text. The arrows go through the files first and then scroll. The centre key opens what is chosen, and in the text it answers.
- A file shows how much of it has come, and then opens by itself. It doesn't if the owner has gone on to something else.
- A new mail asks one thing after the other: to whom, the subject, the text. Then comes one page with all of it, where Send is already chosen. Leaving it in the middle keeps a draft.
- Events of other calendars look like the phone's own in Calendar. Opened, they show first and change only on request, since others may see it.

## Spotify

- What plays is the first row, with its cover. The rest is a list of words, and a search mixes the best of every kind before it offers more of one.
- Now playing has the cover, the two names and the time. The arrows are volume and skipping, and the centre key pauses.
- Home and a closed phone show one line with the song while it plays. It is the lowest, below the newest notice.
- The setup shows four steps and which one is next. Long keys are typed on another device, never on the keypad.

## Clock

- The time and date are at the top, as on Home. Below them are Alarms, Timer and the cities. A row says what matters now: the next alarm, the time left, the time there, with the day if that isn't today.
- Alarms and Timer each have a page of their own. On an alarm, Centre switches it on or off, and Change is the left softkey.
- Add city is the right softkey, and the list shows each city's time before it's chosen. Opened, a city shows the large time, its date and how far ahead or behind it is. It's deleted there. There is room for 12.
- Set time is the left softkey. It opens the page Time of Settings, so there is one place for the clock, the phone's own city and 12 hours.
- Setting the clock by hand turns Automatic off and says so. A page that refuses until another switch is off would be a dead end.

![Clock with an alarm, a running timer, New York and Tokyo in Matrix, the list of cities in One Bit, and setting the clock in Minimal](images/clock.png)

## Calculator

- What is typed is large, with what it comes to so far below it. After = the answer takes the large place and the sum gets smaller. A long sum goes on in another row, each of which begins with a sign.
- The arrows are + − × and ÷, and the page shows them where they are on the phone. \* is the decimal point and # the percent sign.
- Long numbers have the separators of the language that is set: 1,234.5 in English, 1.234,5 in German and 1 234,5 in French.
- The right softkey is Delete, and Clear after =. The Back key also takes one sign away, even after =, and leaves when nothing is left. The left softkey leaves at once. The sum stays for the next visit.
- The last three sums stand above, like on a paper roll. On an empty line there is nothing to add to, so Up goes to the last 30 instead, and a clock takes the place of the + there. Opening one brings it back as it was after =, to go on with its answer or to change it. They are forgotten when the phone is turned off.

![A sum being typed in Matrix, its answer in One Bit, and the earlier sums and a long sum in Minimal](images/calculator.png)

## Calls

A call covers everything, also with the phone closed or locked. The page below is as it was afterwards.

| Keys | While it rings | In a call |
| --- | --- | --- |
| Call | Answer | Switch between two calls |
| End | Decline | End the call on the screen |
| Centre | Answer | Speaker or earpiece |
| Left softkey | Decline | Mute or unmute |
| Right softkey | | Swap, if there are two calls |
| Digits, * and # | | Send the tone and show it |
| Volume | Stop the ringing, without declining | Louder or quieter, also with the phone closed |

- There is no softkey for ending a call. The phone has a key for it, and one beside Speaker would be pressed by mistake.
- Keys do nothing in the first half second of a new call. They were meant for the page before.
- Closing the lid ends the call, unless the sound goes to the speaker, a headset or Bluetooth. Opening it doesn't answer.
- **Only a key that says so makes a call**: Call, or the centre key on a number, a match or a Call row. Right never does. If a call can't be made the screen says why.

Phone shows the calls of the past until a number is typed. Call opens it from Home, so pressing Call twice calls the last one again, and a digit, * or # on Home starts a number. The keys of a name find that person too. Hold 0 for +. Numbers show the spaces that people write, in Britain and North America so far.

SOS on the lock screen opens a dialler for emergency numbers only. It never unlocks the phone. A locked SIM asks for its PIN on Home, after the phone's own lock, or when the owner tries to call. One press of OK is one attempt.

## Themes

| Theme | Look |
| --- | --- |
| Matrix | Green on black, pixel type and icons. The clock is made of letters, and only the rain writes it. It begins dark when the phone starts, opens or closes, and can be read after about two seconds. When a key lights the outside display, or Home comes back, the time is there at once. A letter of the time lights up when the head of a strip crosses it, and then fades evenly for seven seconds until it is hardly brighter than the background. So parts of the time come and go, but it can still be read. A number that is about to change drops off, letter by letter from its foot up, and strips already on their way write the next one. A letter changes only when a head crosses it, and then only one in five. Around the numbers the rain is dimmer. Every strip starts at the very top, and all fall at the same constant speed. They are long and short, bright and faint, and come in showers that pass over a part of the screen while it is quiet elsewhere. |
| One Bit | Ink on paper, two colours and no grey, pixel type and icons. |
| Minimal | White on near black, Inter and thin icons. |

Large text in Settings, Display works in all three. Colours are named by their job (`UI_ACCENT`, `UI_ALERT`), never by value.

## First start

A new phone asks for its language first. Then it offers the mobile network, Wi-Fi, a city for the clock and a PIN, one page each. The right softkey always goes on: it says Next, or Skip or Not now while the page is unanswered, and Start at the end. The centre key does what the page is about, such as Turn on, Choose or Change. Every page but the first can be skipped or changed later in Settings, and Call works all the time. What can go on by itself does: a page that is already answered says so.

## Languages

English, German, Spanish, French, Italian, Dutch, Polish and Portuguese. A language changes every screen at once, with its dates, decimal marks, calendar and the accented letters on the keys. These come right after the plain letters. Word prediction knows only English so far.

![The last page of the first start in Portuguese, Display settings in German, the calendar in Spanish, recent calls in French and the lock settings in Polish](images/languages.png)

Write a text in English where it is shown, and mark it: `T("Open")` translates while drawing, `N_("Open")` marks one in a table. `T("Open|network")` says which meaning. Softkeys, notes, questions and empty screens do it by themselves. Then run `python3 scripts/lang.py`, which adds the text to `lang/*.po`, and translate it there. `tests/languages.sh` draws all screens in all languages and names what is cut off. Names, messages and what the owner types are never translated.

Languages are longer than English, often by half. The softkeys share their row by need, a long title takes the room of the signs beside it, and large text shrinks before it is cut.

## Words

Screens don't explain the keys. Text fields show only whether the next letter is small or a capital. The first start says once how to reach the torch and Home, and Menu, Keys on a web page lists its keys for who wants to know. A note says what a field is for only if its title doesn't.

Labels are one or two plain words. A message says what happened and what to do next. Questions name the action on the key: "Erase", not "Yes".

## Radios

Wi-Fi, Bluetooth and the hotspot have a page each, with the switch in the first row. Wi-Fi and Bluetooth list what is around below it, and the row that the owner is on stays selected while the list changes. Wi-Fi also joins with a QR code, such as the one on a router, and asks before it does. QR Scanner in Tools asks the same when it reads one, and turns Wi-Fi on for it. The row in Settings, Network says how it is: "Off", the network's name or "Failed". Flight mode dims the other switches and says why.

![Scan QR code in the Wi-Fi list, the viewfinder with a made-up picture, and the question before joining](images/wifi-code.png)

## Settings take effect at once

Moving over a theme shows it, and moving over a ringtone plays it. OK keeps it and Back returns to the old one. Anything that can't be undone asks first, and the safe answer is selected.

## Lock

With a PIN set, the phone locks when it closes. Emergency calls and answering work without the PIN. After five wrong PINs there is a wait, which grows. The PIN is stored as a salted hash. There is no other way in, so Settings says so when a PIN is set.

## Add a screen

Write a `struct app` as [app.h](../native/app.h) describes, in a file of its own under `native/tools`, and give it a row in [tools.c](../native/tools.c). Icons come from [ui-assets.py](../scripts/ui-assets.py). Look at it in all three themes with large text on and off.
