# What works on the TA-1168

[OpenFlip](../README.md) · [Image](image.md) · [RAM boot](ram-boot.md) · [Device service](device-service.md)

**Phone** means that somebody saw it work on a real Nokia 2720 Flip. **Computer**
means it's built and its tests pass on a PC or in an emulator, and nobody has
tried it on the phone. Change a row only with the date and commit of the test.

| Part | Lab kernel | Handset image | More |
| --- | --- | --- | --- |
| Starts, all services run | | Phone ¹, in 10 seconds | [Image](image.md) |
| Main screen, keypad, lid | Phone | Phone ¹, moving pictures in one piece at 30 a second ⁴. The side button, End and the envelope do what they should ³ | |
| Cover screen | Phone | Phone ². Its light flashed before the picture ⁴. Mended since, nobody has looked yet | [Cover driver](cover-driver.md) |
| USB cable, serial port | Phone | Phone ¹ ². It stopped after some minutes in ¹ | [RAM boot](ram-boot.md) |
| eMMC, partitions | Phone, read-only | Phone ¹, read-only | [Start](boot.md) |
| Battery temperature, and charging by it | | Phone ⁵ ⁶ ⁷, the temperature: 20 to 29 °C in use. Charging by it: computer | [Heat](power.md#heat) |
| Battery voltage and percent | Phone, voltage | Phone ¹: 98 percent at 4.35 V. Nobody has compared the percentage yet | [Gauge](battery-gauge.md) |
| Charging | Phone | Computer | [Gauge](battery-gauge.md) |
| Wi-Fi | Phone, WPA2 | Phone ¹ ², WPA2. Finds networks at the first start ² ³, online again 2 to 5 seconds after off and on ² ⁷. Hotspot ⁷ ⁸: on after a second with its address and rules, nobody has joined it yet. 0.1 to 1.1 MB a second at -70 dBm ⁷, 2.2 MB another time ⁸. WPA3: computer | [Connections](connectivity.md) |
| Camera | Phone | Phone ²: 15.7 pictures a second, and ⁴ without the cut that the picture had before | [Speed](speed.md) |
| QR codes | Phone | Computer | [QR reader](../native/qr/README.md) |
| Key lights, brightness | | Phone ¹. Off together with the screen ² | [Device service](device-service.md) |
| Torch, vibrator | | Phone: torch ³ by the side button, also with the phone closed ⁴. Vibrator ⁴ | [Device service](device-service.md) |
| Sleep, wake by lid, key, alarm, call | | Phone ⁴: slept for three minutes and woke by the lid, and by the side button for cover and torch. ⁵ It slept until the clock's alarm, two minutes later. ⁸ It sleeps with a cable in, once its side of USB is off. ¹¹ Joined to Wi-Fi it slept for 60 of 75 seconds without leaving the network, and answered every packet sent to it within a quarter of a second. Call: computer | [Battery life](power.md) |
| Loudspeaker, microphone | | Phone ⁹: tones, ring tones and volume, heard by people and by its own microphone | [Sound](handset-audio.md) |
| Earpiece | | Phone ⁹: plays, loud enough and clear at the ear with the loudest call volume | [Sound](handset-audio.md) |
| Headphones | | Computer | [Sound](handset-audio.md) |
| Modem | | Phone ¹⁰, without a SIM card and with its transmitter off: starts in 2.7 seconds, lets the phone sleep, and its calibration stayed the same. Stopping it damaged the kernel's memory, and the phone restarted minutes later. Mended: ¹¹ three starts and stops without a complaint from a kernel that checks its memory | [Radio](radio-bringup.md) |
| Calls, texts, mobile data | | Computer. Phone ⁹: packets for mobile data reach the modem | [Radio](radio-bringup.md) |
| Bluetooth headphones, Hue lights | | Phone ⁶ ⁷ ⁸: on within a second, and finds devices, with Wi-Fi beside it. Pairing, sound and lights: computer | [Connections](connectivity.md), [Lights](hue.md) |
| Location by satellites, Wi-Fi and masts | | Phone ¹²: by Wi-Fi within 4 and 9 seconds, good to 51 metres. Satellites: no request reached the receiver. Mended, on the computer | [Connections](connectivity.md#location) |
| VPN | | Phone ⁸: makes a tunnel, and nothing goes around one without a server. ⁷ It did nothing before. A real server: emulator | [Connections](connectivity.md) |
| Memory card | | Computer | [Device service](device-service.md) |
| Browser | | Phone ³: the search page 2.8 seconds after Go, drawn by the processor. WhatsApp signs in and then needs more memory than there is | [Browser memory](browser-memory.md) |
| Graphics chip | | Phone ⁴: passed its check and drew the browser's pages. YouTube stopped after two seconds for another reason | [Adreno 304](../board/nokia-beatles/gpu/README.md) |
| Video decoder | Phone: H.264 and VP8 up to 720p, in a test of its own | Switched on, for the browser. Not run in the system yet | [Video decoder](video-decoder.md) |
| FM radio, second SIM | | No | |
| Motion sensor | | The phone has none. Nokia's board description names only the two lid switches, and its kernel has no driver for one. So turning the phone can't change the screen | |

¹ Two RAM tests on 2 January 2027 with commit `5bc282a`, without a browser and with the
modem off.

² A RAM test on 2 January 2027 with commit `615ab55`, also without a browser and with the
modem off.

³ A RAM test on 2 January 2027 with commit `db75064`, with the browser `92a099d` and the
modem off.

⁴ A RAM test on 2 January 2027 with commit `1e471e6`, with the browser `d0980cc` and the
modem off. The camera's driver loaded by itself.

⁵ A RAM test on 2 January 2027 with commit `455a783`, with the same browser and the modem
off.

⁶ A RAM test on 2 January 2027 with commit `9bfef0f`, with the same browser and the modem
off. Memory was compressed with zstd, up to 512 MB.

⁷ A RAM test on 2 January 2027 with a build that joined pull requests 30 to 36, the browser
with the graphics chip and the modem off. [The phone tried itself](#the-phone-tries-itself):
30 parts passed. It also came back by itself from a crash of the shell, the phone service
and the device service, each within 4 seconds.

⁸ A RAM test on 2 January 2027 with commit `6f481d0`, without a browser and with the modem
off. The phone tried itself: 34 parts passed and none failed.

⁹ A RAM test on 2 January 2027 with commit `914a4bd`, without a browser, without a SIM card
and with the modem's transmitter off. 15 parts passed. The four that failed were
faults of the test.

¹⁰ The same with commit `7240572`. 24 parts passed. One failed: a warning of the kernel about
the codec's clock at the modem's second start. Sound worked. The emulator shows the same
warning and that it is mended.

¹¹ The same with the system of commit `395f6ba` and a browser, and with the kernel, its modules, the
device service and the radio scripts of `df1b976`. The kernel checked its memory (`slub_debug=FZPU`). Every part of the modem's
check passed, and the kernel had nothing to report after seven minutes.

¹² Two RAM tests on 2 January 2027 by a window, without a SIM card, with pull requests 82 and 91
before they were joined: once with the modem's transmitter off, once with it on.

## The first tests of the image

All run from RAM and end after ten minutes, or earlier if the battery leaves its
limits. Nothing is written to the phone. Stop at the first failure and keep the
text from the USB port. It names no network and no number, but read it before you
share it.

Start with the battery between 40 and 90 percent, the phone open and the cable
in. The [commands](image.md#a-ram-test) start it and write the report that the
tables below speak of. `openflip#` on the USB port is a root shell on the phone,
for any serial terminal at 115200 baud once the script has ended.

### The phone tries itself

Most parts need nobody. With the lid open and a Wi-Fi network joined, this takes about
six minutes in the shell on the cable, and it can start as soon as the phone is up:

```sh
sh /usr/libexec/openflip/phone-check.sh        # quick: without the sleep. sleep: only that
```

It writes one line for each part, `PASS`, `FAIL` or `SKIP`, and no name or number. It goes
through the memory, the warmth, the battery, the lights, the vibrator, the camera, Wi-Fi off
and on, the speed of the network, the hotspot, a VPN whose server doesn't exist, Bluetooth's
search, and programs that crash. For the sleep it takes itself off the cable, lets three
alarms wake the phone, and comes back after up to four minutes. Then `cat
/run/phone-check.txt` has all of it. An older test image can run
[the file](../board/nokia-beatles/handset/rootfs-test/usr/libexec/openflip/phone-check.sh) from `/run`.

`battery-test.sh` beside it measures two and a half hours of standby, and `power-look.sh
screen` lists in two minutes what keeps the phone busy while nothing happens. [Battery
life](power.md#how-to-measure) says more.

It can't see or hear. Whether a picture is upright, a light is bright or a buzz is strong
still needs a person, once after each change to that part, with the steps below.

### 1. It runs

Nobody presses anything until the script says that the first report is done, about
two minutes after the transfer. Step 2 can follow in the same ten minutes.

| Look at | It passes if |
| --- | --- |
| Main screen | The home screen is there within 30 seconds after the transfer |
| `systemctl is-system-running`, `--failed` in the report | `running`, and no unit |
| `systemctl is-active` | Four times `active` |
| `dmesg` | No line that comes again and again from `mmc`, `spi`, `ci_hdrc` or the regulators |
| `openflip-device status` | A battery percentage, charging, and a card if there is one |
| `MemAvailable` | Above 250 MB without the browser, and no lower at the end |
| `ls /sys/class/leds` and the rest | A `kbd_backlight`, the torch, the battery, `wlan0` only after Wi-Fi was on |
| `OPENFLIP_GUARD` lines every 20 seconds | 3.4 to 4.405 V. They end with `time 600 s`, and the phone is back in its loader |

### 2. Lights, keys and lid

| Do this | It passes if |
| --- | --- |
| Look at the keys while the screen is lit, best in the dark | The key light is on |
| Touch nothing for 30 seconds on the home screen | Screen, its light and the key light go off. A key brings all of it back |
| Press each key once in **Tools > Key test**, or watch the shell react | None is missed or wrong |
| Close the phone, press a volume key, open it | The cover shows the time, goes dark, and the main screen comes back. The cover's light comes on once, together with the time |
| `openflip-device set torch on`, then `off` | The light at the camera |
| `openflip-device vibrate 300` | One short buzz |
| `openflip-device set brightness 3`, then `12` | Darker, then brighter |
| Camera in Tools, indoors by day and in the evening | A picture bright enough to recognise a face. QR codes read at once |

### 3. Sleep

Pull the cable first: a computer on it keeps the phone awake. The test shell is
gone without it, so look at the journal afterwards.

| Do this | It passes if |
| --- | --- |
| Close the phone for two minutes, then open it | The screen is on within a second |
| The same with End and with the keypad | It wakes each time |
| Timer for one minute, close the phone | It rings on time. Without sound it vibrates |
| `journalctl -b -u openflip-device \| grep -i slept` | One line for each sleep, with the key or the lid as its reason |

### 4. Wi-Fi

| Do this ⚡ | It passes if |
| --- | --- |
| Settings, Wi-Fi, on, choose the home network, type the password | Online within 30 seconds, and the clock is right |
| The same in a network that only allows WPA3 | Online. This is the least certain one |
| Off and on again, also within a second | Online by itself |
| `dmesg \| grep -i 'cold boot'` after the first start | `cold boot complete`. With `expected cold boot completion` the processor is started once more by itself |
| `date` half a minute after going online | Right to the second |

### 5. Modem and sound

**Only with a checked backup of the phone's calibration**, and the owner's go-ahead
for exactly this test. On an installed phone the modem's firmware writes to its own
partitions. In a RAM test it can't: its changes stay in memory and the kernel refuses
every write to the phone's storage. It needs an image that was built with `--modem`,
where somebody starts the modem by hand.

**First without a SIM card, and nothing transmits.** Without one a phone only listens
([3GPP TS 23.122](https://www.etsi.org/deliver/etsi_TS/123100_123199/123122/15.05.00_60/ts_123122v150500p.pdf),
clause 3.5), and ours switches the transmitter off as soon as the modem answers. What would
switch it on again, ModemManager, doesn't start in a RAM test before somebody did `touch
/run/openflip-may-transmit`, the Settings can't either. That needs a yes of its own.

```sh
sh /usr/libexec/openflip/phone-check.sh modem
```

In about five minutes it starts the modem three times, and stops it at once if there is a
SIM card or the transmitter isn't off. It plays tones from the loudspeaker and the earpiece,
hears them with the phone's own microphone, sends a few packets on the way for mobile data,
which end in the modem, sleeps for a while with the modem on, and compares the modem's partitions with how they were. For the sleep the cable goes quiet. Put the phone down open, in a quiet room. Nobody has to be there.

**Then on air, still without a SIM card**, if the owner said yes to transmitting. Put the
phone on a window sill, as it listens for satellites for up to three minutes:

```sh
touch /run/openflip-may-transmit
sh /usr/libexec/openflip/phone-check.sh air
```

The check turns the mobile network on as Settings does, through the service for calls. In about
eight minutes ModemManager finds the modem, the modem looks for masts and says how well it hears
them, the receiver for satellites counts them, flight mode goes on and off, and the phone sleeps
beside all of it. Without a card a phone may only listen and make emergency calls. The check
makes no call and sends nothing, and shows neither the networks' names nor the place. It goes on
air only after the modem said that every slot is empty. With a card, or without an answer about
it, it stops the modem (`python3 -B tests/phone-check-air.py` proves that with a made-up modem).

**Where the phone is** is a check of its own, with the transmitter off and the same yes as
the first one. Put the phone by a window with Wi-Fi on:

```sh
sh /usr/libexec/openflip/phone-check.sh place
```

It says how long it took to find the place by the Wi-Fi around and how sure that is, then how
many satellites the receiver heard within three minutes and whether they gave a place. It never
shows the place.

With a card the phone joins the network, and that has an effect outside: texts that wait for
the owner arrive in the test and are gone with it. So tell the owner first.

Then follow the [radio tests](radio-bringup.md#tests-on-the-phone) from step 4 and the
[sound tests](handset-audio.md).
