# Lights

The Lights Tool switches Philips Hue lights that have Bluetooth. It needs no bridge, no account and no internet.

**It was tested with simulated lights only. No real bulb has been tried yet, and Bluetooth doesn't run on the phone so far.**

## Use it

| Key | In the list | On a light's own page |
| --- | --- | --- |
| Centre | On or off | On or off |
| 1 to 9, 0 | 10 to 90 percent, full | The same |
| Right | Opens the light's page | Brighter, warmer or the next colour |
| Left | Back | Darker, cooler or the colour before |
| Up, Down | Chooses a light | Brightness, warmth or colour |
| Right softkey | Add, rename, forget | |

With two or more lights the first row is all of them. OK turns all off if any is on. A name that you give a light stays on this phone.

Opening the Tool connects to the lights. They are let go 15 seconds after you leave it, or after five minutes without a key. A search ends after 30 seconds. Apart from that, the Tool uses no Bluetooth.

## Add a light

A new light can be added at once. Choose Add, hold the phone close to it and pick it from the list. Philips allows ten lights for each phone and gives the range as about 10 metres.

A light that is already used refuses other phones, until one of these:

- In the Hue app: Settings, Voice assistants, Google Home or Amazon Alexa, Make discoverable. Newer versions of the app may not have this.
- A reset. Hold a Hue dimmer switch close to the light and press on and off together for about 10 seconds, until the light flashes. Or use Reset in the Hue app.

After a reset a light has a new Bluetooth address. Forget it on the phone and add it again. Forgetting one on the phone doesn't tell the light, so it has to be freed the same way before it can come back.

## How it works

[hue.h](../native/hue/hue.h) is what the screen sees. [bluez.c](../native/hue/bluez.c) does it through BlueZ's D-Bus interface, and [fake.c](../native/hue/fake.c) makes up five lights for the PC and the browser.

A light only obeys once it's paired, without a code. Then each thing it can do is a characteristic of its own. What a light can't do is missing there.

| What | Characteristic | Value |
| --- | --- | --- |
| On | `932c32bd-0002-47a2-835a-a8d455b859dd` | 0 or 1 |
| Brightness | `932c32bd-0003-…` | 1 to 254 |
| Warmth | `932c32bd-0004-…` | Mired in 16 bits, low byte first. 153 is daylight. Most go to 454, some to 500. 65535 while it shows a colour. |
| Colour | `932c32bd-0005-…` | CIE x and y in 16 bits each, low byte first, 65535 is 1. All bits are set while it's white. |
| Name in the Hue app | `97fe6561-0003-4f62-86e9-b71ee2da3d22` | Text. Read once, when the light is added. |

- **The colour format is worked out, not documented.** One note has the bytes a light gave for red and blue. Read this way they are the red and blue corners of Philips' gamut C.
- **The name is never written.** The HueBLE notes warn that this is untested and might break a light.
- `932c32bd-0007-…` can set several things in one go. It isn't used, since older lights may not have it.
- The search takes every low energy device and looks for the service `fe0f` in its data. BlueZ's own filter only sees services that a device lists, and the notes found this one in the service data.
- Only the last brightness counts while a key is held. Each light has one call under way, so a slow one holds up no other.
- The names and addresses are saved as `hue`. The pairing itself is kept by BlueZ.

## Tests

`make pc` presses keys on the real screens with the lights of `fake.c`. `python3 -B tests/hue-lights.py` runs `bluez.c` against a simulated BlueZ on a private bus. It covers adding, refusing, a light without power, a lost pairing, a held key, Bluetooth going off and on, and letting go.

To check on a real light:

- Does it advertise as expected, and does pairing work with BlueZ?
- How long does connecting take, and how many lights can the phone hold at once?
- Does an early OK switch it correctly, and does it flash at its old brightness when a digit turns it on?
- Which error comes when the light has forgotten the phone?
- Are the colours what their names say?

The phone also needs BlueZ, and something that powers the adapter when Bluetooth is switched on in Settings. The Tool only changes that setting.

## Sources

Only facts were taken from these, no code.

- Notes on the services and values: [shinyquagsire23](https://gist.github.com/shinyquagsire23/f7907fdf6b470200702e75a30135caf3) and [lemmi](https://gist.github.com/lemmi/5adfdd2dadd744c553157a2546fc4572)
- HueBLE, MIT: [values](https://hueble.readthedocs.io/en/latest/api/backend.html), [pairing](https://hueble.readthedocs.io/en/stable/usage.html)
- [philble](https://github.com/npaun/philble), BSD-3-Clause: ranges
- [hue_ble_bash](https://github.com/walter5138/hue_ble_bash), no licence stated: colour bytes that a light reported
- [Home Assistant](https://www.home-assistant.io/integrations/hue_ble/): making a light discoverable, and its new address after a reset
- [Nordic DevZone](https://devzone.nordicsemi.com/f/nordic-q-a/111190/ble-bonding-to-philips-hue/483416): pairing without a code, with one device only
- Philips: [without a bridge](https://www.philips-hue.com/en-us/explore-hue/faq/controls/how-to-connect-philips-hue-without-a-bridge), [reset](https://www.philips-hue.com/en-us/support/article/how-to-factory-reset-hhilips-hue-lights/000004)
- BlueZ: [adapter](https://man.archlinux.org/man/org.bluez.Adapter.5.en), [device](https://manpages.debian.org/testing/bluez/org.bluez.Device.5.en.html), [characteristic](https://man.archlinux.org/man/org.bluez.GattCharacteristic.5.en)
