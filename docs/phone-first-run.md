# Calls, tools and lights on the phone

What a person has to try on a real Nokia 2720 Flip, in this order. Everything
here passes on a PC and in the ARM emulator with a simulated modem. **None of it
has run on the phone yet.**

Steps marked ⚡ transmit. Only the owner presses those keys.

**Never dial 112, 911 or 999 as a test.** The simulated modem covers them.

## Without the radio

Needs the shell, and `openflip-device` with the sound card for steps 1 and 2.

| | Do this | It passes if |
| --- | --- | --- |
| 1 | **Clock**, Timer: set one minute, start, close the phone | It rings through the loudspeaker and vibrates, the cover says so, and a key stops both at once |
| 2 | **Clock**, Alarms, New: an alarm two minutes ahead, then leave the phone dark | It wakes and rings within a second of the minute |
| 3 | **Messages**: write half a message, press End, open it again | The text is there. After a restart too, if `/var` is on the phone's storage |
| 4 | **Calculator**, **Calendar**, **Clock**: a few keys each | No key is missed and nothing flickers |

## With a SIM card

Needs the [handset kernel](../scripts/handset-kernel.py), the
[radio packages](../configs/handset-radio.fragment), the
[handset root](../board/nokia-beatles/handset/rootfs), `openflip-device`,
`openflip-phone` and the shell in one image. Use a SIM with a known PIN and have
a second phone at hand.

| | Do this | It passes if |
| --- | --- | --- |
| 1 | Start it and look at the status bar | The radio is off. `GetDetail` below starts with `false` |
| 2 ⚡ | **Settings > Network**, flight mode off | The PIN is asked for. After the right one the operator's name and bars appear within a minute |
| 3 | Look at the clock | Time and time zone are right |
| 4 ⚡ | Call it from the second phone, answer with the Call key | It rings and vibrates, shows the number, and both sides hear each other |
| 5 ⚡ | In that call: left key, OK, then the End key | Mute works, the voice moves to the loudspeaker and back, and the call ends on both phones |
| 6 ⚡ | Call again and don't answer | The cover and **Notices** show it, and **Phone** lists it as missed |
| 7 ⚡ | Send it a text of 200 letters with an ä and an emoji | It arrives once, as one message |
| 8 ⚡ | Answer that text | It arrives, and the phone shows it as sent |
| 9 ⚡ | Dial the second phone | Ringing tone, voice, and the length of the call in Phone |
| 10 ⚡ | Mobile data on, Wi-Fi off, open a page | It loads |
| 11 ⚡ | Close the phone for five minutes, then call it | It wakes and rings before the caller's third tone |
| 12 | Flight mode on | The bars go and no call comes through |

A wrong PIN costs one of three attempts. The screen shows how many are left.

What the service thinks, as root:

```sh
p=org.openflip.Phone1
dbus-send --system --print-reply --dest=$p /org/openflip/Phone1 $p.GetStatus
dbus-send --system --print-reply --dest=$p /org/openflip/Phone1 $p.GetDetail
openflip-device status
```

`GetStatus` is `true 4 2 1` and a signal in percent when all is well: ModemManager
runs, the modem is on, the SIM is ready and the phone is in its home network. The
other numbers are in [phone.h](../native/phone/phone.h). Replies to `GetCalls` and
the journal of ModemManager contain phone numbers, so leave them out of reports.

## A ride

On a ride that you take anyway. Nobody books one for a test.

| | Do this | It passes if |
| --- | --- | --- |
| 1 | Book with Uber, then press End | Home shows "Finding a driver", then the car, its plate and the minutes |
| 2 | Close the phone and wait | The front screen lights up and the phone sounds when the car is there. The minutes are those of Uber. |
| 3 | Open Uber from Notices | The ride's page is there at once |
| 4 | Open Maps for a minute, then press End | Within a minute the notice has new figures again |
| 5 | After the ride | The notice is gone, and `openflip-device status` no longer says `held: background` |

## Lights

Needs Bluetooth and a Hue lamp that has it. [Add a light](hue.md#add-a-light) says
what to do in the Hue app first.

| | Do this | It passes if |
| --- | --- | --- |
| 1 ⚡ | **Lights**, right softkey, Add, close to the lamp | The lamp is in the list within 30 seconds and can be added |
| 2 ⚡ | Switch, brightness, a colour | The lamp follows within half a second |
| 3 ⚡ | Restart the phone and open Lights | The lamp is still known |
