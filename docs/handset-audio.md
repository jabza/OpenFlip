# Sound on the TA-1168

**The loudspeaker and the microphone work on the phone** (2 January 2027, a RAM
test without a SIM card), and the earpiece plays. Headphones and calls ran only
against an emulated DSP. The gains below are careful guesses until somebody measures them.

The phone's own microphone heard this from the loudspeaker, with the phone open on a
table, in thousandths of full. The tone was 12 dB below full.

| Tone | Heard | Twice and three times it |
| --- | --- | --- |
| 300 Hz | 1.6 | 0.1 and 0.1 |
| 600 Hz | 7.9 | 0.1 and 0.2 |
| 1 kHz, media at 30, 60 and 100 % | 3.7, 11.6 and 52.4 | up to 0.5 and 1.5 |
| 1 kHz, ring at 80 % | 22.2 | 0.1 and 0.7 |
| 2 kHz | 19.2 | 0.0 and 1.0 |
| 4 kHz | 36.9 | 0.1 and 0.4 |
| 8 kHz | 22.9 | 0.5 |

So the loudest setting adds 3 % of its own. The earpiece is made for an ear and far
fainter here: as loud as the loudest call the microphone heard 3.0 of 2 kHz, and 0.4 of
1 and 3 kHz, where the room had nothing. At the ear that is loud enough and clear.

## How sound reaches the ear

The audio DSP is a part of the modem processor. Without running modem
firmware there is no sound card, also for music. Flight mode keeps the
processor running with its transmitter off.

| Output or input | Way |
| --- | --- |
| Loudspeaker | RX3 → class-D amplifier inside the PM8909. No external amplifier and no GPIO. PM8909 lacks the PM8916's boost converter |
| Earpiece | RX1 → EAR amplifier inside the PM8909, at its lower step of +1.5 dB |
| Headphones | RX1 and RX2 → HPHL and HPHR |
| Microphone | AMIC1 → ADC1 → DEC1. In a headset: AMIC2 → ADC2 → DEC1 |
| Plug, headset button | The codec's own detection (MBHC), as jack controls and the input device `msm8916 Headset Jack`. No GPIO |
| Media | `hw:0,0` (MultiMedia1) → AFE port 0x1000, 48 kHz stereo S16. Recording: port 0x1005 → `hw:0,1` (MultiMedia2) |
| Call | VoiceMMode1. The DSP connects modem and codec by itself while both voice PCMs are open |
| Bluetooth call | AFE ports 0x3000 and 0x3001, 8 kHz mono |

**The phone's device tree numbers the Bluetooth ports 136 and 137. Linux gives
those to `USB_RX` and `LPI_MI2S_RX_0`**, and has no number for the internal
Bluetooth ports. With 136 and 137 the whole card fails to register. Patch 0216
adds 149 and 150, and [20-audio.dtso](../board/nokia-beatles/handset/dt/20-audio.dtso)
puts them into the tree. It also gives the sound buffers 512 KiB of their own.
The card appears whenever the modem's processor starts, and needs its memory in
large pieces. With a web page open the phone had none left, so the card failed
(`can't create pcm MultiMedia1 :-12`) and the phone stayed silent.

## Kernel

Patches 0200 to 0220 in
[handset/patches](../board/nokia-beatles/handset/patches). Each names its source.

| Patch | What |
| --- | --- |
| 0200–0207 | The q6voice drivers, from msm8916-mainline |
| 0208–0210 | DSP version, the older clock command of ADSP 2.6, VoiceMMode1, from msm89x7-mainline |
| 0211 | The codec's clock before any port is open, and again after the output port stops |
| 0212 | The codec of PM8909: Qualcomm's register values, loudspeaker without boost |
| 0213 | Less pop in the headphones, from msm89x7-mainline |
| 0214 | The codec's clock stops half a second after the last sound. The card comes back after the modem restarts |
| 0215 | On this phone no volume goes above 0 dB, whoever asks |
| 0216 | The Bluetooth ports, for calls only |
| 0217 | The buffers come from memory of their own, 128 KiB for each stream instead of 512 |
| 0218 | The codec can sleep again after the modem went while something played |
| 0219 | A headset is noticed also after the modem's restart. Before, its interrupt wrote into freed memory |
| 0220 | The modem stops within a second while something plays, not after twenty |

The GPIO jack patch for the Nokia 800 Tough (`7e7d6b25d8e2`) is not needed.

## Mixing

[/etc/asound.conf](../board/nokia-beatles/handset/rootfs/etc/asound.conf) has
three devices. `default` plays media and records, `ring` plays ring tones and
alarms, and `call` plays the other side of a [call on Signal or Telegram](messages.md#calls). All mix in `dmix`, 48 kHz stereo S16, 20 ms periods, 160 ms in all.
Each has its own volume control, which ends at -6 dB so that two loud sounds
together don't clip.

- A program needs group `audio` and the system's IPC namespace. So a unit must
  not set `PrivateIPC=` or `PrivateDevices=`. WebKit's own sandbox is fine.
- The shared memory is open to every user (`ipc_perm 0666`). The browser
  can't hand it to a group from inside its sandbox, and a ring tone then
  failed with "Permission denied". The sound devices stay with the group.
- Programs should play at 48 kHz. Other rates are converted simply, unless
  the image has alsa-plugins with libsamplerate.
- The DSP driver accepts only multiples of 480 frames.

## Routes and volumes

[audio.c](../native/device/audio.c) owns the mixer.

- **Media and rings** go to the headset when one is plugged in, else to the
  loudspeaker. `AudioRoute` picks another output until the next plug.
  `AudioRoute("off")` goes back to automatic.
- **A call** starts at the earpiece, or the headset if one is plugged in.
  Plugging in or out moves it. Media is silent meanwhile. A ring stays
  audible, -20 dB from the loudspeaker and -30 dB at the ear. The last 0.2
  seconds of a ring tone are let go before the earpiece opens.
- **A call on Signal or Telegram** comes from a program and not from the modem.
  `ChatAudio` opens `call` for it at the earpiece, the loudspeaker or the headset,
  with the volume of calls, and is silent otherwise. Media is silent meanwhile. A call of the phone
  network takes the output away from it. Its echo is taken out by WebRTC.
- **Muting** sets the microphone's digital gain to zero. It ends with the call.
- **Without a card** every value is unknown and every request fails with
  `ENODEV`. If the modem stops, the card goes and a call's sound ends. The
  card comes back by itself, the call doesn't. A program that holds the card
  while paused is [ended](radio-bringup.md), as the modem would wait for it.

| Output | Media | Call, 0 to 100 % | Why |
| --- | --- | --- | --- |
| Loudspeaker | -4 dB | -30 to 0 dB | Left and right are added for one speaker |
| Earpiece | -14 dB | -30 to 0 dB | It lies on the ear |
| Headphones | -6 dB | -36 to -4 dB | About 0.25 V at most for a full tone if the output gives 1 V. EN 50332-2 allows 0.15 V for music, which is far below a full tone |

These add to the -6 dB of the mixer. Bananarchy ran a real 2720 Flip with up
to 0 dB. The owner held the earpiece to the ear at 0 dB, the loudest call, on
2 January 2027: loud enough and clear. So its amplifier stays at the lower of
its two steps (`RX_EAR_CTL`, 0xf19e, bit 5 would add 4.5 dB).

## What is missing

- **Music over Bluetooth** needs a program that encodes it (A2DP).
- **Calls over Bluetooth** need a hands-free gateway that answers the headset
  and opens the voice link. The path from the DSP is ready. `audio.c` takes it
  only while such a link exists, and else uses the earpiece.
- The headset's button arrives as a key. It pauses [Spotify](spotify.md) and does nothing else yet.
- No echo or noise settings are sent to the DSP. Hands-free calls may echo.

## Checks

    python3 -B tests/audio-route.py
    python3 -B tests/audio-guest.py --handset OUT --alsa DIR

The first tests the routing without a card, and that the test notices when a
safeguard is taken out. The second boots the phone's kernel in QEMU with the
sound part of the phone's device tree, the real drivers, alsa-lib,
`asound.conf` and `audio.c`. Only the DSP and the codec's registers are made
up. It checks mixing, recording, calls, headsets, the sandboxed browser user, a
DSP that stops answering and one that restarts, all of it with no memory left
in the kernel's area for devices. It cannot show that the real
DSP accepts the commands, nor how anything sounds. With a kernel built with
`CONFIG_KASAN` it also fails when a driver touches freed memory. That found 0115
and is worth the half hour after every change to what happens when the DSP goes.

On the phone, `sh /usr/libexec/openflip/phone-check.sh modem` comes first, with the
[owner's go-ahead](hardware.md#5-modem-and-sound). It starts the modem's processor
without transmitting, plays tones from the loudspeaker and the earpiece at several
pitches and volumes, and says how much of each the microphone heard, and how much of twice
and three times the tone, which a strained loudspeaker adds.

Then in this order, and stop at the first that fails. Keep the phone
away from the ear until step 4 was heard from a distance.

1. `cat /proc/asound/cards` shows `msm8916`. `dmesg | grep ADSP` gives the
   firmware version.
2. `openflip-device status` says `route speaker`. `aplay -D default` of a quiet
   48 kHz file plays from the loudspeaker, `aplay -D ring` at the same time. After
   `openflip-device chat-audio earpiece`, `aplay -D call` plays at the ear, and after `off` nowhere.
3. Plugging headphones in moves the sound and `headset` becomes 1.
4. `openflip-device call-audio earpiece` in a real call: both sides hear each other. Then
   `speaker`, `headset`, mute, `off`.
5. `arecord -D default -f S16_LE -r 48000 -c 1` holds speech.
6. A minute after the last sound the phone draws as little as before it.
