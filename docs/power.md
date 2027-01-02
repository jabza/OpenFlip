# Battery life on the TA-1168

**Nobody has measured what the phone uses yet.** It describes what the handset
kernel is built to do and how to check it. Each statement stays a claim until
somebody writes a measurement next to it. [Awake](#measured-awake) has some.

The kernel parts are the patches `0100` to `0114` and `0404` in
[handset/patches](../board/nokia-beatles/handset/patches), the overlay
[10-power.dtso](../board/nokia-beatles/handset/dt/10-power.dtso) and the power
block of [kernel.config](../board/nokia-beatles/handset/kernel.config). The
percentage has [its own page](battery-gauge.md).

## What sleep means here

`/sys/power/mem_sleep` offers `s2idle` and nothing deeper. This phone has no PSCI
firmware, and Linux knows no other way to switch the whole chip off.

| Part | Asleep |
|---|---|
| Programs, timers, drivers | Stopped |
| Both processors | Each switched off by its own power controller (`standalone-power-collapse`) |
| Processor clock | The slowest step, 100 MHz, set before sleep |
| Memory and bus clocks | 19.2 MHz, if no driver holds more |
| Both displays, their light, the torch, the vibrator | Off. The cover shows nothing, and the main display has no power. [Sleeping instead](cover-driver.md#off-and-on-again) would let it wake up in half the time |
| USB | Its supplies are off without a cable, and its clocks stop ([0113](../board/nokia-beatles/handset/patches/0113-chipidea-msm-stop-the-clocks-asleep.patch)) |
| Modem, Wi-Fi processor | Run on by themselves and sleep by their own rules |
| PMIC: clock, charger, keys | Run on |
| Shared L2 cache, interrupt controller, core voltage, crystal | **Stay on** |

The last row is the known limit. Switching those off needs the chip's second
interrupt controller (MPM) to watch every wake signal. Linux connects it for keys
and lid only. Bananarchy tried the deeper state on this phone and lost the
interrupts of the modem, Wi-Fi and USB. So it stays out until each of these has a
path through the MPM.

## What wakes it

| Event | Path | Default |
|---|---|---|
| Lid opens or closes, side button, volume up | `gpio-keys` | on |
| End key, at the PMIC | `pm8941_pwrkey` | on |
| Any other key | `keypad` | on while the phone is open |
| Cable in or out | the charger | on |
| Alarm | the PMIC's clock through `timerfd` with an `_ALARM` clock | on |
| Call, SMS, network change | a message from the modem | on |
| Wi-Fi packets for the phone, not broadcasts | the Wi-Fi driver arms its own interrupt ([0404](../board/nokia-beatles/handset/patches/0404-wcn36xx-stay-joined-while-the-host-sleeps.patch), [more](connectivity.md#wi-fi)). Not tried on the phone yet | on while connected |
| Bluetooth | a message from the Wi-Fi processor | off |
| Mobile data packets | the data channel's two interrupts ([0114](../board/nokia-beatles/handset/patches/0114-bam-dmux-mobile-data-wakes-the-phone.patch)). Not tried with a network yet | on |
| Battery getting empty | the phone looks by itself, every three hours to ten minutes ([how often](device-service.md#battery)) | on |
| Overheating | the temperature sensor | on |

Each switch is a `power/wakeup` file. Before each sleep the [device service](device-service.md)
switches the keypad off if the lid is closed, as a pocket may press the lid onto the
keys. End stays on, in case the lid's switch is ever wrong. A modem that reports every
change of signal strength wakes the phone each time, so the
[phone service](phone-service.md) should ask for fewer reports before sleep.

Two faults in Linux are mended for this. The power manager's answers were switched
off too early, which cost five seconds for each late request. And messages from
the modem did not end the sleep. Both are in `0102`.

## Idle while awake

* The `schedutil` governor picks between 100 MHz and 1267 MHz. The phone's fuses
  decide how much of that this chip may use.
* Two changes of its speed are at least 3 ms apart, as each waits for the power
  manager. `0110` leaves out what that one was told before.
* While a screen is lit, [openflip-device](device-service.md) holds it at 998 MHz or
  more, so that a key finds the phone awake. [Speed](speed.md) says why.
* A processor without work switches itself off after about 1.3 ms.
* Ten seconds after start the buses drop from full speed to what is asked for
  (`CONFIG_FW_DEVLINK_SYNC_STATE_TIMEOUT`). `0104` keeps them from dropping to zero.
  This is the biggest single saving, and the change most likely to bring out a
  driver that never said what it needs. USB, the screen's bus and the storage do
  now (`0107` and [50-bus-speeds.dtso](../board/nokia-beatles/handset/dt/50-bus-speeds.dtso)).
* The core voltage falls from its highest level to nominal and no lower. Flash
  storage, the display's SPI and USB need nominal and do not ask for it.

### Measured awake

On the phone with Wi-Fi joined, the modem off and the cable in, on 2 January 2027
(`power-look.sh`, 20 seconds each):

| | Home screen | Dark, kept awake |
| --- | --- | --- |
| Each processor switched off | 94 to 96 % of the time | 97 to 99 % |
| Clock | 998 MHz, as wanted | 100 MHz for 80 % |
| Busiest program | The shell, 4.5 % of one processor | 1 % |
| Supplies on | eMMC, 1.8 V for the pins, USB's two, both of the screen | The first four |

The shell's share is the falling letters of the Matrix home screen, 24 pictures a second.
**Matrix rain** in Settings switches them off. USB's supplies go off without a cable.

## Heat

At 85 °C the processor slows down. At 100 °C the phone switches off, and if
programs do not manage that in 15 seconds, the kernel does. The PMIC's own
shutdown stays as the boot firmware set it. Linux does not touch it, because its
driver would switch off one of its stages.

The battery is charged by its temperature, with the limits of the phone's first
software ([patch 0111](../board/nokia-beatles/handset/patches/0111-lbc-battery-temperature.patch)):

| Battery | Charging |
| --- | --- |
| Below 1 °C | None |
| Below 15 °C | 360 mA |
| 15 to 45 °C | 540 mA, up to 4.375 V |
| Above 45 °C | 450 mA, up to 4.1 V |
| Above 50 °C | None |

Each limit ends 2 °C later. The kernel reads the thermistor every 30 seconds while a
cable is in. That software went up to 55 °C, with the charger's own comparator switched
off. Ours leaves it on: it stops charging at about 0 and 50 °C, without Linux and while
the phone sleeps. Settings says "too warm" or "too cold" beside
the percentage when nothing is charged. The charger also stops after the time limit of
the boot firmware. Linux shows `Not charging` then.

On the phone it read 29.3 °C with commit `455a783`, in use on the cable. Nobody has
seen the limits at work yet. `openflip-device status` shows `battery_deci_c`, which is
the room's temperature in tenths after an hour switched off. `dmesg | grep 'tenths of a
degree'` has one line from the start and one for each change. Don't heat or cool the
phone for a test.

## Hangs and crashes

The PMIC's watchdog is `/dev/watchdog0`. It restarts the phone if the program that
holds it stops for 60 seconds. It is stopped during sleep. systemd can hold it with
`RuntimeWatchdogSec=30`. It restarts the hard way, which may erase the messages below.

The last 256 KiB of kernel messages are kept at `0x9fa80000`, above all firmware
memory. After a warm restart they are in `/sys/fs/pstore`. The loader reads the same
place: `fastboot oem ramoops console`. A longer power cut erases them.

## Expected budget

1500 mAh: each 1 % per hour is 15 mA. The figures are **estimates**, drawn from
Bananarchy's notes on the same phone with Linux 6.12. It measured 5 % per hour
(75 mA) with the screen off before it mended its buses.

| Asleep | mA |
|---|---|
| Processors off, cache and core on, memory at 19.2 MHz | 10 to 15 |
| Modem waiting for calls | 5 to 15 |
| Wi-Fi connected | 10 to 18 |
| **Sum without Wi-Fi** | **15 to 30, or 2 to 4 days** |

Left for later, in the order of what it saves:

1. Let storage, SPI and USB ask for their core voltage, then let it fall in sleep.
2. Route the modem, Wi-Fi and USB through the MPM, then switch off L2 and crystal.

## How to measure

In a RAM test `sh /usr/libexec/openflip/battery-test.sh` does it alone in two and a half
hours: asleep for an hour with Wi-Fi and for 50 minutes without, after 40 minutes in which
a battery fresh from the charger settles. It reads the resting voltage and turns it into
percent an hour and mA. The cable can stay in: patch
[0112](../board/nokia-beatles/handset/patches/0112-lbc-run-from-the-battery.patch) keeps the
charger off meanwhile (`charge_behaviour`, `force-discharge`), and the phone runs from its
battery. With `pull` somebody takes the cable out instead. Two hours at 30 mA are about 50 mV
near a full battery, and the reading is good to a few mV.

On an installed phone: no cable, no SIM first, full battery, lid closed.

1. `cat /sys/power/suspend_stats/success` and `last_failed_dev` before and after.
   Pass: success grows by one per sleep and nothing failed.
2. `cat /sys/devices/system/cpu/cpu0/cpuidle/state1/s2idle/time` before and after.
   Pass: it grows by almost the time asleep (in microseconds).
3. Note `capacity` and the time, leave it for eight hours, note them again. Pass:
   16 % or less lost (30 mA). Then the same with a SIM, and with Wi-Fi.
4. `cat /sys/power/pm_wakeup_irq` after each wake, and look the number up in
   `/proc/interrupts`. Pass: it is the key, lid, cable or alarm you used.

For more, build once with `CONFIG_DEBUG_FS`, `CONFIG_QCOM_STATS` and
`CONFIG_QCOM_RPM_MASTER_STATS`. `clk/clk_summary`, `interconnect/interconnect_summary`
and `pm_genpd/pm_genpd_summary` in `/sys/kernel/debug` then name who holds what.
