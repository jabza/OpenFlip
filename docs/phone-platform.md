# Files, clock and sounds of the shell

What the screens need from the phone without being a screen is in
[platform.h](../native/platform.h). [platform.c](../native/platform.c) and
[platform-alert.c](../native/platform-alert.c) do it on the phone.
[platform-fake.c](../native/platform-fake.c) pretends to on the PC and in the
browser.

**The sound card, the system service, the modem and setting the clock were only
simulated. Nothing here has run on a phone.** The ARM program was linked with
ALSA and passes its self-test in an emulator.

## Where the files are

In `/var/lib/openflip/shell`. systemd makes the folder for
[openflip.service](../board/nokia-beatles/units/openflip.service) with mode 0700,
and the files have mode 0600. They aren't encrypted.

| File | What's in it |
| --- | --- |
| `settings` | One line of text for each setting |
| `lock` | The lock code's hash and the wrong tries. Never the code itself |
| `home-keys` | What the keys on Home open |
| `notices` | Notices that weren't cleared |
| `words` | Words that the owner chose or spelled, the last one first. 400 at most, and none from a password field |

`Pictures`, `Videos`, `Music` and `Documents` in the same place hold [what was saved there](media.md#where-the-files-are).

Other Tools add files of their own with `store_save()`. Contacts, texts and the
call log are in the [phone service's file](phone-service.md#records), mails and the events of other
calendars in the [mail service's](mail.md#how-it-works), what [Spotify](spotify.md#how-it-works) needs in
`/var/lib/openflip-spotify`, and web apps keep theirs
in `/var/lib/openflip-web`.

A file is written under another name, synced and then renamed. So after a crash
or a pulled battery there's the old one or the new one, never half of one. If
saving fails the old one stays.

Without the folder, or if it's read-only, the files are in memory and the phone
works until it's turned off. **The RAM images keep `/var` in memory too**, so
there everything is gone at power-off.

## Erasing them

In a RAM image, turn the phone off. On an installed system, **Erase everything**
in Settings has `openflip-device` leave a mark and restart the phone. Before
anything else opens a file, [erase.sh](../board/nokia-beatles/handset/rootfs/usr/libexec/openflip/erase.sh)
then deletes what is in `/var/lib`, `/var/log`, `/var/cache`, `/var/spool` and
`/var/tmp`: settings, the lock code, contacts, texts, calls, pictures, documents, Wi-Fi
networks, paired devices and sign-ins. Only the updater's two folders stay, or
the phone wouldn't know which system to start. The mark goes last, so after a
power cut the next start erases the rest. The memory card and the SIM aren't
touched. [erase.py](../tests/erase.py) tries all that in a scratch folder.

To erase single files by hand, stop their program first, since it would write
them back.

## The clock

The network's time sets the clock if **Settings > Time > Automatic** is
on. That happens when the clock was never set, is more than 2 seconds behind or
more than 10 ahead. The network tells whole seconds and some of them late, so a
clock that's a little ahead is left alone.

It isn't used if it isn't between 2026 and 2100, or came more than 12 hours ago.
If the shell started again in between, that can be 24.
If the kernel says that the clock is synchronised, as timesyncd does over Wi-Fi,
that one is better and stays.

**Set clock**, which Clock opens too, turns Automatic off. Then the shell tells
`openflip-device`, and neither the operator's time nor timesyncd changes the clock
until Automatic is on again. See [Connections](connectivity.md#time).

The shell runs as root and keeps one capability, `CAP_SYS_TIME`. It doesn't write
the battery-backed clock. A time sample over USB only changes what's displayed,
until the clock is really set.

`zone_set()` changes the time zone of the shell alone. `/etc/localtime` stays.
[phone_zone_hint()](../native/zone-hint.h) names the city in the list whose time
fits the SIM network's country and offset. In a country with several zones, or
when the two don't fit, it may not know one. Settings, Time, City begins at it and
calls it suggested. The owner still chooses.

`card_find()` and `card_load()` read small files right on the memory card. The VPN
page uses them.

## Sounds and vibration

One thread plays the tones and talks to the system service, so a card or service
that hangs never holds up a key. It sleeps when nothing plays.

* It plays 48 kHz, 16 bits, one channel, to the ALSA device `ring`, which has to
  exist and accept that. The volume is already in the samples.
* A call outranks an alarm, then a timer, then a message. Ring, alarm and timer
  repeat until they're stopped. A ring takes 3 seconds to its full volume.
* Alarms and timers sound in every profile.
* A second caller only makes the phone vibrate, as it's at the ear. In the silent
  profile it doesn't even do that.
* If the card is missing, busy or breaks, it still vibrates if that's on. Every
  2 seconds it looks for the card again. A message doesn't wait for it.

`org.openflip.Device1` does what needs more rights. Nobody waits for its answers
except for `AudioRoute("speaker")`, and for that 0.3 seconds at most. If it starts
later, it's told the present state.

| Method | When |
| --- | --- |
| `AudioRoute(s)` | `speaker` before a sound, even with a headset in, and `off` after it, which leaves the choice to the device |
| `Vibrate(u on, u off, u repeats)` | For one round at a time, in ms. `0, 0, 0` stops |
| `Inhibit(s "alert") → h` | Held while something rings or vibrates |

## The rest of the hardware

[hardware.c](../native/hardware.c) keeps one client of the same service for the
screens: [client.h](../native/device/client.h). It reads the radios and the
battery, and sends brightness, the keypad light, the media volume, the torch, the
wake time, Wi-Fi, Bluetooth, the hotspot and switching off. Only the shell's main
loop uses it, and no call waits, except for `Inhibit("screen")` with 0.2 seconds
at most. That one is held while a display is lit. The display goes dark first,
and then the phone may sleep.

On the PC, in the simulator and in the tests, [fake.c](../native/device/fake.c)
stands in for the service. There a Wi-Fi password of zeros is wrong.

Without the service, Settings says "Not available yet" and the torch stays dark.
When the battery is nearly empty, the service switches the phone off and the
screen says so before.

## Words

[words.c](../native/words.c) finds words for one key press per letter. The list
has 55,596 English words, British spelling first, in the order of their keys, so
a key press costs a binary search and one pass over the words that start that
way. That takes about 2 ms for a single key in the ARM emulator and far less from
the second key on. The list is 484 KB before compression.

Rude words aren't offered until the owner has spelled them once. In 198 words of
made-up texts the first offer was right 183 times, and the second one always
after that. To change the list, edit [words.py](../scripts/words.py) and run it.

## Tests on a PC

```sh
gcc -std=c11 -fsanitize=address,undefined tests/platform-files.c native/files.c -o /tmp/files
mkdir /tmp/files.d && /tmp/files /tmp/files.d
/usr/bin/python3.12 -B tests/platform-alert.py
/usr/bin/python3.12 -B tests/phone-modem.py settings_start settings settings_clock
```

[platform-files.c](../tests/platform-files.c) kills a writer 60 times and lets
each step of a save fail. [platform-alert.py](../tests/platform-alert.py) looks at
every sample that a simulated card played, and once at what ALSA's own library
wrote to a file. Starting and stopping take less than 50 ms there. The last line
runs Settings against the phone service. Starting the shell sends it no command.
