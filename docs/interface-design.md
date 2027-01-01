# Interface design

OpenFlip is a tool phone. It opens quickly, does one thing and gets out of the way. Inspirations are the Light Phone, Punkt, old Nokias, the Steam Deck and the Nintendo Switch.

Every native screen draws with the kit in [ui.h](../native/ui.h). A screen says what it shows. The kit decides fonts, colours, positions and icon styles, so a new theme needs no change in any tool. [Try the screens](development.md#interactive-simulator) in a browser.

## One grid

| Rows | Content |
| --- | --- |
| 0 to 27 | The screen's title on the left. Network, Wi-Fi and battery on the right. Home shows the OpenFlip mark. |
| 28 to 287 | The screen. Lists have large rows, and a bar at the side shows how far down you are. |
| 288 to 319 | What the left softkey, the centre key and the right softkey do. |

The outside display is 240 × 240 and has no softkeys. It shows the time, one line about what is waiting, or a call.

## Keys mean the same everywhere

- **Centre** acts on the selection. Its label is always in the middle.
- **Left softkey** and **Back** go back. In a list, so does Left. Right opens.
- **Volume up**, held for 0.7 seconds, switches the torch. It works on every screen, during a call, and with the phone locked or closed. A short press still shows or changes the volume. The status bar shows a light while the torch is on.
- **Right softkey** has at most one extra action, such as Delete.
- **End** goes Home from anywhere. It never deletes or sends.
- **Hold a digit** in a text field to enter the number. **#** changes between small letters and capitals, and nothing else.
- Nothing needs a double press or a hidden gesture.

## Home and Tools

Home is the time. One line below it says what is waiting, and the line is absent when nothing is. Four keys open what the owner picks in Settings, Home keys. Tools is one flat list with an icon beside each name, in a fixed order.

## Themes

| Theme | Look |
| --- | --- |
| Matrix | Green on black, pixel type and icons. The clock is made of the falling letters. |
| One Bit | Ink on paper, two colours and no grey, pixel type and icons. |
| Minimal | White on near black, Inter and thin icons. |

Large text in Settings, Display works in all three. Colours are named by their job (`UI_ACCENT`, `UI_ALERT`), never by value.

## Words

Labels are one or two plain words. A message says what happened and what to do next. Questions name the action on the key: "Erase", not "Yes".

## Settings take effect at once

Moving over a theme shows it, and moving over a ringtone plays it. OK keeps it and Back returns to the old one. Anything that can't be undone asks first, and the safe answer is selected.

## Lock

With a PIN set, the phone locks when it closes. Emergency calls and answering work without the PIN. After five wrong PINs there is a wait, which grows. The PIN is stored as a salted hash. There is no other way in, so Settings says so when a PIN is set.

## Add a screen

Write a `struct app` as [app.h](../native/app.h) describes, in a file of its own under `native/tools`, and give it a row in [tools.c](../native/tools.c). Icons come from [ui-assets.py](../scripts/ui-assets.py). Look at it in all three themes with large text on and off.
