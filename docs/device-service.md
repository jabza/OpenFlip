# The device service

`openflip-device` is one process that owns the battery, the lights, the
vibrator, sound routes, sleep, the memory card, the radio switches, the VPN and
the location. The
shell and `openflip-phone` ask it over D-Bus and open no device file of their
own. If it crashes, systemd starts it again within a second. Clients read
"unknown" in between.

The checks below ran on a PC and in QEMU. [What works](hardware.md) says which parts
somebody has seen on the phone.

| Part | Where |
| --- | --- |
| Calls for C programs | [client.h](../native/device/client.h), with `client.c`, or `client-stub.c` where there is no system bus |
| Calls inside the service | [module.h](../native/device/module.h). `internal.h` is for the files in the next row |
| Battery, lights, sleep and off, card and free space | `battery.c`, `lights.c`, `power.c`, `storage.c` in [native/device](../native/device) |
| Radios, VPN and location | [Connections](connectivity.md) |
| Who may call what | [org.openflip.Device1.conf](../native/device/org.openflip.Device1.conf) |
| Unit, memory card | `openflip-device.service`, `media-card.mount` and `60-openflip-device.rules` in the [handset root](../board/nokia-beatles/handset/rootfs/usr/lib) |
| Build | `make -f scripts/native.mk device` |

## Sleep

Nothing else may write to `/sys/power`. The phone sleeps when all of this is
true. `openflip-device status` shows the first thing in the way as `awake_for`.

* No program holds an inhibitor (`device_inhibit`). It ends when its
  descriptor closes, so also when the program crashes.
  The shell holds one for the screen, and one for what goes on without it, such as the page of a ride.
* The screen is dark: the backlight's `bl_power` is not 0 or its brightness is.
  Inner screen and cover share this light.
* No call audio, no torch, no vibration.
* No computer on the USB cable. A charger alone doesn't keep the phone awake.
* Any wake time can really be set in the clock chip.
* Two minutes have passed since the start of the phone.

Then the service reads `wakeup_count`, waits three seconds and writes the same
number back. The kernel refuses it if a key, the modem or anything else woke
the phone in the meantime, and the three seconds start again. A program that
was woken by a call has that long to take an inhibitor. After a packet from Wi-Fi it's one
second, as the program that gets it has nobody else to tell. After every wake the
journal has one line: how long it slept and which interrupt ended it.

The kernel doesn't announce a dark screen. So the shell holds an inhibitor
named `screen` while either screen is lit, blanks the screen and **then**
closes it. Without that the service notices at its next look, up to 30 seconds
later. Music, downloads and ringing alarms need an inhibitor too.

**Inhibitors outlive a restart of the service.** systemd keeps a copy of each
descriptor and hands it back.

**Wake times.** There is one for each D-Bus connection, and the earliest counts.
A time in the past clears it. It stays when its program goes away, so a shell
that crashed still gets its alarm. At worst the phone wakes once for nothing.
The service doesn't store the times. `client.c` sends its own again to a
restarted service. The kernel's alarm timer carries the time over to the clock
chip relative to that chip's count, so it doesn't matter that the chip can't be
set. It can't start a phone that is off.

## Battery

* Low from 15 percent and critical from 5. Each goes away 3 percent higher, or
  at once when the battery charges.
* A step of more than 5 percent has to be confirmed by a reading a minute
  later. Time asleep widens that step.
* At 2 percent, or below 3.3 V, for a minute and not charging, `battery_empty`
  becomes 1. The shell should say so. 30 seconds later the phone turns itself
  off, unless it is charging by then. During a call only the voltage counts.
* A phone asleep wakes for a look at its battery: every three hours at most, every half
  hour from 20 percent, every ten minutes from 5, and two minutes after a reading that
  says empty. Each look takes three seconds. Without it a battery that runs out overnight
  would end in a hard power cut, with no warning before.
* `charge_stop` is 1 or 2 when a cable is in and the charger refuses a battery
  that's too cold or too hot. Settings shows it beside the percentage.
* The service reads the battery when the kernel reports a change and every
  30 seconds while the phone is awake. That timer never wakes the phone. It's
  the only one that runs when nothing happens.

## Lights, memory card, off

* Brightness 1 to 14 and the keypad light are kept. The keypad is lit only
  together with the screen. The torch is off after every start and stop.
* While the screen is lit the processor runs at 998 MHz or more. See [Speed](speed.md).
* Vibration ends after 30 seconds, whatever was asked for. The kernel ends each
  pulse itself.
* A card with FAT or exFAT is checked, then mounted at `/media/card` for root
  only, without programs, devices or setuid. It's the first partition, or the
  whole card if it has none. The image needs the folder `/media/card`,
  util-linux's `fsck` and `mount`, `fsck.vfat` and `fsck.exfat`. Write with `fsync`: a card that is pulled out
  loses what was still in memory.
* Factory reset writes `/var/lib/openflip/factory-reset` and restarts. The
  early boot [erases the data](phone-platform.md#erasing-them). If systemd refuses the restart, the file goes
  again.

## Who may call what

| Caller | May |
| --- | --- |
| root: the service and the shell | Everything |
| user `openflip-phone` | Also switch radios (`Radio`, `SetRadio`) |
| group `openflip`, for `openflip-phone` | Read the state, lights, vibration, sound, call audio, wake time, location, inhibit |
| user `openflip-mail` | Inhibit |
| group `audio` | Read the state, volume, output, inhibit |
| everybody else, such as web content | Nothing, not even the signals |

`/var/lib/openflip/device/clock-by-hand` is there while the owner sets the clock
([Time](connectivity.md#time)). `/var/lib/openflip/device/settings` has the kept settings, with the hotspot's
password, which root alone can read back with `HotspotSettings`. VPN
configurations are in `/var/lib/openflip/vpn`, the last place in
`/var/lib/openflip/location`, and the routers and masts that it learned in `nearby` beside it. Only root can read any of them. Passwords come over the bus or from standard
input, never as an argument, and no message repeats them.

## Tests

    python3 -B tests/device-service.py
    python3.12 -B tests/device-radio.py
    python3.12 -B tests/device-vpn.py
    python3.12 -B tests/device-location.py
    python3 -B tests/device-sleep.py --kernel zImage --root DIR --cc DIR/../host/bin/arm-linux-gcc

The first builds the service with the address and undefined behaviour checks of
gcc and runs it on a private bus with a made-up `/sys`. It needs
`libsystemd-dev` and `dbus-daemon`, and root for the policy and the card. The
next three do the same for the radios, the VPN and the location with a made-up
systemd, ModemManager, kernel netlink, GeoClue, satellite receiver and `curl`. With
`GEOCLUE=/usr/libexec/geoclue` the last one also tries the real GeoClue, with a made-up Wi-Fi. The last boots the handset kernel in QEMU and lets it really sleep and wake by
the alarm. `DIR` is an unpacked ARM root with busybox, D-Bus and libsystemd.

### On the phone

Run each line as root. Keep `journalctl -fu openflip-device` open beside it.

| Do | Pass |
| --- | --- |
| `openflip-device status` | Battery, charging, brightness, keypad light and torch have values, not `unknown` |
| Pull and plug the cable with `openflip-device watch` running | `cable` and `charging` change within a second or two |
| `openflip-device set brightness 1`, then `14` | The screen follows. After a restart it's still 14 |
| `openflip-device set torch on`, then `systemctl restart openflip-device` | The torch goes out |
| Wi-Fi on, `openflip-device set clock by-hand`, then `date -s 12:00` | It stays at 12:00, also after Wi-Fi off and on and after a restart. `set clock networks` puts it right within a minute |
| `openflip-device vibrate 200 200 3` | Three short pulses |
| No cable to a computer, lid closed | `slept N s, woken by irq N gpio_keys` after opening it |
| `openflip-device wake-at +120`, close the lid | It wakes after two minutes, `woken by irq N pm8xxx_rtc_alarm` |
| Call the phone while it sleeps, ten times | It rings every time, `woken by irq N smd-edge` |
| `openflip-device inhibit` in one terminal, lid closed for a minute | `status` says `held: terminal`, and there is no `slept` line until Ctrl-C |
| Put in a card, copy a file, pull the card out while it's open | `card 1` with sizes, then `card 0`. `/media/card` is empty and nothing hangs |
| `openflip-device vpn add test < wg.conf`, `vpn on test`, Wi-Fi on | `vpn online` within 15 seconds, and `curl https://ifconfig.me` shows the server's address |
| The same with a wrong server address in the file | `vpn failed`, and `curl` gets no answer at all |
| `openflip-device location` with Wi-Fi on, indoors | A place within a few seconds, and `location off` in `status` after Ctrl-C |
| The same under the open sky in flight mode | A place within a few minutes, good to 50 m or better. The journal says how many satellites it heard |
| Close the lid with `location` running | It still sleeps, and there are no wakes by `smd-edge` every second |
| Leave it closed overnight | Count the `slept` lines and compare the battery. Many short sleeps point to a noisy wake source |
