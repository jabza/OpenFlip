# TA-1168 battery gauge

The [handset kernel](#the-percentage-in-the-handset-kernel) computes a percentage
from voltage. On the phone it has shown a percentage, which nobody has compared
with anything yet. The RAM test kernels further down
show none: the PM8916 driver of Linux 6.18 supplies voltage only, and the percentage
of the old 6.12.1-msm8916 build came from a downstream software model.

## The percentage in the handset kernel

The PM8909 cannot measure current. It averages the battery's voltage for about 53
seconds and hands that over. Patch
[0101](../board/nokia-beatles/handset/patches/0101-vm-bms-battery-percentage.patch)
turns it into `capacity`, patch
[0100](../board/nokia-beatles/handset/patches/0100-lbc-charge-status-and-cable-wake.patch)
adds the charge phase to `status`. The rules are one file without any kernel calls,
`openflip-gauge.h` in patch 0101.

**Voltage at rest is known, voltage in use is not.** The table in the board
description maps resting voltage to percent. A phone that is awake reads lower: 4.0655
V right after a resting 4.1345 V in [this trial](#usb-off-refresh-trial). On the
charger it reads higher. So the gauge adds 60 mV on battery power, a little less than
was seen, and takes 60 mV off on the charger. Both fade to nothing where they could do
harm: the first towards 3.4 V, the second towards the charger's limit of 4.375 V. The
60 mV rest on one pair of readings. They are the first thing to check on the phone.

| Situation | What the percentage does |
|---|---|
| Battery power | Only falls. The highest of the last four readings counts, so a burst of load changes nothing. At most 1 % in 100 s, or in 50 s when it is far behind or near the end. That is 540 mA or 1080 mA |
| Charging | Only rises, at most 1 % in two minutes and half that near the charger's voltage limit. Stops at 99 %. It falls only if the voltage leaves no other explanation |
| Charger says done | 100 %. If the cell runs down while the charger still says done, it falls again and `status` reads `Not charging` |
| Cable in, no current (heat, cold, time limit) | As on battery power, because the battery feeds the phone. `status` reads `Not charging` |
| After sleep | The PMIC measures the resting voltage in sleep. The percentage falls to it, as far as the time asleep allows |
| 0 % | Two readings in a row at or below 3.4 V, the cell's design minimum. Never from the table. `capacity_level` is `Critical` then |
| Start after a restart | Goes on with the number kept in the PMIC |
| Start after power-off | The resting voltage from before the start. The kept number if it differs by 5 % or less. The first reading can correct it once |
| No good reading for ten minutes | `ENODATA`, which the screen shows as unknown |

A reading counts when both references are right and the ADC agrees within 150 mV. That
is looser than the 25 mV for `voltage_now`, which drops a reading whenever the load
changes at the wrong moment.

None of this writes to the charger. The 4.375 V setting, the 540 mA limit, the safety
timer and the 4.400 V check are as before. What a cold or warm battery gets is
[in Battery life](power.md#heat).

### What was tested

`python3 -B tests/battery-model.py` takes the real file out of the patch, compiles it
on the PC and runs it against a simulated cell with this phone's table. It covers
whole discharges, load steps, long and short sleeps, charging, a charger that never
restarts, a loose cable, an empty cell, wrong starting values and a stale resting
voltage. On whole discharges with 0.05 to 0.35 ohm and 60 to 600 mA, the percentage
stayed between 9 below and 15 above the truth. At 0 % the cell still gave at least
3.23 V under 450 mA. The simulation shows that the rules hold. It says nothing about
this battery.

### What to check on the phone

1. Read `capacity`, `voltage_now`, `voltage_ocv` and `status` right after start, and
   the kernel line `gauge: open-circuit`. Pass: the open-circuit voltage is a few
   hundredths of a volt above `voltage_now`.
2. Let it run from full to empty with the screen on, noting time and percentage every
   ten minutes. Pass: no step above 1 %, no rise, and the last 10 % last at least a
   quarter of an hour. Note the voltage at the end.
3. Charge it from nearly empty, switched on. Pass: `Charging`, then
   `Full` and 100 %. Note how long it stays at 99 %. Much over an hour means that the
   two minutes per percent are too fast.
4. Restart it, and switch it off for ten minutes. Pass: the percentage differs by 5 %
   at most.
5. Read it, let it sleep for eight hours, read it again. Pass: one plausible fall.

## Earlier USB voltage warning

**Working diagnosis, 1 January 2027.** The first [USB-off refresh](#usb-off-refresh-trial)
supports a software conversion error in the live BMS reading. Replaying
the two references brings it within 2.646 mV of VADC. Both [USB stops](#usb-stop-comparison)
also fit the reference conversion within 6 mV of the preceding ADC
reading. Neither stop has a simultaneous ADC record. The physical voltage
at the earlier 4.482 V report remains unknown.
The older conversion gives 4.377 V for the same inferred raw code, about
2 mV above the configured 4.375 V charger setting. The [USB-off readings](#usb-off-screen-results)
also fit the older scale more closely, but all four photos show `BMS INITIAL`.
The actual cell voltage during charging remains unverified.

The five-minute kernel-managed cover trial reported `voltage_now` of 4,415,700,
4,434,600, 4,466,700 and 4,482,000 µV in that order. USB was online.
The peak first appears on line 66 of the local log `out/review/prompt-driver-session.jsonl`.
The first sample equalled the boot OCV. The OCV later became unavailable as
expected. Each of the repeated USB records between changes can represent the
same cached hardware sample. Neither current nor temperature was available.

The **merged** device tree, SHA-256
`35344fc2059ad86f8ff79e1634f1e6ba547c7b5bac6dbc98c4095c1fc5339bc8`,
specifies 4,400,000 µV for the battery design maximum and 4,375,000 µV for
`qcom,fast-charge-safe-voltage`. The LBC source clamps its requested voltage
to that latter setting. The 540,000 µA report is the configured current limit.
These values describe configuration. No direct voltage, current or temperature
measurement was made outside the PMIC. The kernel's health comparison would
classify these samples as above design.

The subsequent timed WebKit runs checked both channels using the original
conversion. The [updated Wi-Fi RAM build](#reference-calibration-in-the-wi-fi-ram-build)
changes live BMS conversion and retains both voltage limits and checks.
The monitor gives an above-design reading priority over the capacity badge
and a foreground web view. The Windows monitor warns on the first high sample
and each subsequent new peak, even without a valid capacity. Duplicate readings
stay quiet. A missing or lower sample leaves clock synchronisation disabled for
the rest of that session. The original ten-field USB format is unchanged.
This is diagnostic software. It has no control over the charging circuit.

### Comparing the two voltage scales

The tested 6.18.71 BMS object multiplies the raw code by 300 microvolts.
The previous pinned `pm8916_bms_vm.ko` uses integer division of
`raw * 292969` by 1000. This accounts for a potential 2.4% difference
before filtering. Applying only the two scales to the same codes gives
the following diagnostic comparison.

| Inferred code | Logged 6.18.71 reading (microvolts) | Old scale alone (microvolts) |
| ---: | ---: | ---: |
| 14719 | 4415700 | 4312210 |
| 14782 | 4434600 | 4330667 |
| 14889 | 4466700 | 4362015 |
| 14940 | 4482000 | 4376956 |

The final estimate is near the configured charger limit. This cannot
establish the physical voltage. The previous driver also averaged valid
FIFO slots. Preserve the logged values and warning until independent
measurement can distinguish scaling error from a charging fault.

## Comparing the VM-BMS and VADC paths

The USB-off comparison is [recorded below](#usb-off-screen-results).
No external voltage measurement is planned. The earlier browser
RAM run had three distinct samples before disconnection.

| 6.18.71 VM-BMS (mV) | Reconstructed code | Old factor (mV) | Qualcomm before reference correction (mV) |
| ---: | ---: | ---: | ---: |
| 4339.8 | 14466 | 4238.089 | 4238.073 |
| 4446.6 | 14822 | 4342.386 | 4342.371 |
| 4455.6 | 14852 | 4351.175 | 4351.158 |

Only column one came from the handset. The archived stock Linux 3.10.49
configuration includes QPNP VM-BMS, linear charger and voltage ADC drivers.
The two matching stock board descriptions include VBAT_SNS with a 1:3
divider, 625 and 1250 mV references, a 4400 mV battery ceiling and a 540 mA
setting. [Qualcomm's VM-BMS implementation](https://android.googlesource.com/kernel/msm/+/36a516db1e0a12b4735cc2f95a0c1c9371d40334/drivers/power/supply/qcom/qpnp-vm-bms.c#1024)
uses a nominal ADC step and also applies reference calibration. Identifying
the same driver family does not prove the factory binary uses identical
arithmetic. The discrepancy existed between two driver implementations.
No specific recent upstream change has been established as its cause.

### Offline preflight

The screen profile uses a separate two-core DTB, SHA-256
`82121016605fa47a6b08912b0b5603e6099e019e9d212d48cb02a13e4c7c9d4c`.
It adds only the PMIC voltage ADC and its required references. ADC setup
programs the converter. The charger driver retains the ordinary hardware
configuration, so booting via USB can enable charging before the probe runs.
The sample reader makes no charger writes. Do not use this test to justify
charging a suspect pack or to change the voltage limits.

    python3 -B scripts/cover-driver-build.py --vadc-screen
    py -B scripts/boot-ram.py --vadc-screen
    py -B scripts/compare-battery.py

The second command is the Windows offline validator. The third replays
the historical readings. The separate serial-only profile is not part
of this screen test.

### What to record

The disconnected screen trial runs from RAM, mounts no phone storage and
starts neither the browser nor systemd on the handset. The Fastboot ACK is
only evidence of transfer. USB must be removed for a reading. A cable
return, unknown cable state, missing supply, invalid sample or out-of-range
reading stops the test. Keep USB disconnected after shutdown. There is no
saved device log to retrieve by reconnecting.

* One photo of **BMS CHANGED** captures the first complete pair with a
  changed gauge value. PREV BMS and PREV ADC show the preceding complete
  pair in mV. The three raw codes, OCV, LBC SET and ALT belong to the new
  pair. The time beside BMS CHANGED is elapsed time in seconds when the
  change was observed. The sensor reads are sequential. A refresh which
  returns the same code is invisible to this test.
* BMS is the Linux gauge, initially seeded with cached OCV. VADC uses
  VBAT_SNS and the two references on the same PMIC. ALT recomputes BMS
  with the older scale. It is not a third physical measurement.
* OCV is the gauge's cached open-circuit value. LBC SET is the charger
  voltage setting. Neither is another live measurement. NA means the
  driver did not supply a usable value. The USB-off test waits up to 120
  seconds for a change. The earlier 50-second test only captured initial
  readings in the four photos. Once a change is captured, the screen holds
  that frame for about 15 seconds for a photo, then requests power-off.
  Both voltage paths and USB state are still checked about once per second
  throughout the hold. A stop supersedes the photo immediately. A run that
  ends on BMS INITIAL alone is inconclusive.
* To replay a photo, multiply BMS in mV by 1000. Save a line containing
  `OPENFLIP_VADC`, that integer in µV, VBAT RAW, REF 625 and REF 1250,
  separated by spaces. Run `py -B scripts/compare-battery.py --log FILE`.
  Use the displayed BMS value, never ALT, as the first input.
* A consistently smaller VADC-to-ALT error after BMS updates favours
  the scaling explanation. Closer agreement with BMS argues against it.
  A stale gauge, changing load, unstable references or two readings that
  disagree with both models leave the question open. Neither channel
  establishes the battery's true voltage or the charger's cutoff.

The loader acknowledged builds `269827cc` and `7c8d7f2e`, but the old
logo stayed visible. The latter went dark after about 45–60 seconds.
Neither run yielded a readable pair. The kernel has no framebuffer
console, so fb0 registration alone does not ensure an active DRM display.
Build `e7d8529a` checks the inner panel geometry and requests
`FB_BLANK_UNBLANK` once before drawing. A voltage stop can show the
out-of-range BMS value when USB is confirmed offline.

### USB-off screen results

On 1 January 2027 the TA-1168 displayed the diagnostic after RAM boot of
`e7d8529a66b821cd99832f9e96041c48986920bf09c40b9296dfee8cdfa9f1b1`.
All four photographs showed **USB OFF** and **BMS INITIAL**. Each showed
4313.4 mV for both BMS and OCV, 4212.3 mV for ALT and 4375.0 mV for LBC SET.
The charger setting is a configuration value. No phone storage was used
to log these readings.

| Photo | VBAT RAW | REF 625 | REF 1250 | VADC shown (mV) | VADC recalculated (mV) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 38785 | 31124 | 37493 | 4130.4 | 4130.355 |
| 2 | 38773 | 31126 | 37493 | 4126.9 | 4126.941 |
| 3 | 38780 | 31116 | 37493 | 4128.4 | 4128.408 |
| 4 | 38783 | 31126 | 37495 | 4129.2 | 4129.179 |

All four conversions reproduce the screen to 0.1 mV. The average VADC
was 4128.7 mV with a 3.4 mV spread. BMS was 184.7 mV above the mean.
The older factor applied to the same inferred code of 14378 reduced
that gap by 101.1 mV, leaving 83.6 mV. Applying each pair of references
to the reconstructed BMS code as an experiment left a mean gap of
51.1 mV. The extra digits above document integer arithmetic, not sensor
accuracy.

These photos do not establish that the gauge refreshed after boot.
The initial value could still be cached OCV while VADC samples the cell
under load. A changed BMS value alongside the raw codes would provide
a better comparison. The two paths share a PMIC. Leave the warning and
voltage limits in place.

Replay the [four transcribed records](../tests/fixtures/ta-1168-vadc-e7d8529a.txt)
in photo order with `py -B scripts/compare-battery.py --log tests/fixtures/ta-1168-vadc-e7d8529a.txt`.

### USB-connected results

All readings below are in mV. Each run kept the same BMS value. In the
WebKit runs it was also identical to the boot OCV. Repeated USB records
therefore do not establish multiple independent updates of the gauge.

| RAM run | Pairs | BMS | Older scale | VADC min / mean / max |
| --- | ---: | ---: | ---: | ---: |
| [Serial comparison](../tests/fixtures/ta-1168-usb-22a3b1a6.txt) | 11 | 4320.9 | 4219.6 | 4317.6 / 4323.6 / 4327.8 |
| Wikipedia | 60 | 4378.5 | 4275.9 | 4329.5 / 4345.3 / 4354.4 |
| Wikipedia with keypad input | 60 | 4386.3 | 4283.5 | 4329.8 / 4346.4 / 4354.6 |

Replay the first row with `py -B scripts/compare-battery.py --log tests/fixtures/ta-1168-usb-22a3b1a6.txt`.
In that run the largest BMS difference was 6.927 mV. The old scale
averaged 104.018 mV below VADC. In the longer WebKit runs BMS averaged
33.2 and 39.9 mV above VADC. These comparisons include the initial cached
reading. See the [first changed pair](#usb-off-refresh-trial) for a
comparison after the gauge updated without USB.
The original peak had no paired VADC record. These tests do not establish
the physical peak or charger cutoff.

### Wi-Fi trial stop

The USB-connected `0217baad` trial logged 46 complete pairs. BMS stayed at
4272.0 mV, equal to boot OCV. VADC ranged from 4252.3 to 4280.8 mV with
a mean of 4269.3 mV. The last complete pair was 4272.0 and 4279.8 mV.
The next report was `OPENFLIP_WEB_POWER_STOP 2 4410300 1` in
`out/review/wifi-probe-20270101-184531.txt`. The BMS value exceeded
the 4400 mV test limit by 10.3 mV. There is no matching ADC record for
that sample. The phone returned to its diagnostic loader.

The driver initializes the reported voltage from the last OCV and replaces
it on a FIFO update. A step in the report can reflect a refresh of the
cached reading. Recalculating code 14701 using 292.969 µV per count gives
4306.9 mV. This is an alternative conversion of the same code. It cannot
establish the instantaneous cell voltage or whether the charger stopped.
Keep the original test limits.

The conversion ratio is 300 / 292.969, about 1.024. Applying the same
ratio to the guard would restore the previous raw trip point under
simple scaling. This assumes the previous conversion was accurate for
live samples, which the available pairs do not establish. The RAM test
keeps the 4,400,000 µV maximum on both channels. It does not change the
charger setting. A change during the ADC reads discards the incomplete
pair. If either channel exceeds the limit, the test stops without
waiting for another pair.

### USB-off refresh trial

The [two photographed records](../tests/fixtures/ta-1168-vadc-5a8220e5.txt)
from RAM image `5a8220e5` reproduce the displayed values. The middle row
comes from PREV BMS and PREV ADC in the second photo. It has no raw codes.
All voltages in the table are mV. Both photos show USB OFF, OCV 4267.5
and LBC SET 4375.0.

| Sample | Linux BMS | VADC | ALT (older scale) | BMS with both references, offline |
| --- | ---: | ---: | ---: | ---: |
| Initial at 19 s | 4267.5 | 4071.5 | 4167.5 | 4134.5 |
| Immediately before refresh | 4267.5 | 4063.2 | — | — |
| First changed pair at 52 s | 4197.6 | 4062.8 | 4099.2 | 4065.5 |

Across the last two samples, the gauge fell 69.9 mV while the displayed
VADC fell only 0.4 mV. The OCV stayed fixed. This is consistent with the
driver replacing the cached value with a live sample. At 52 s the inferred
BMS code was 13992. Restoring the 0x6000 offset gives 38568, just nine
counts above VBAT RAW 38559. The 625 and 1250 mV reference codes were
31118 and 37495. Using them on both channels yields 4065489 and 4062843 µV.
The differences from VADC are +134.757 mV for Linux, +36.379 mV for ALT
and +2.646 mV with the references, calculated before display rounding.

This favours investigating reference calibration on fresh readings.
[Qualcomm's reference driver](https://android.googlesource.com/kernel/msm/+/36a516db1e0a12b4735cc2f95a0c1c9371d40334/drivers/power/supply/qcom/qpnp-vm-bms.c#1060)
also applies a further compensation step which this replay omits. Sharing
the chip and references limits this comparison to internal agreement.
One USB-off refresh cannot establish the physical charging voltage or
justify raising the guard. Keep any candidate conversion diagnostic only.

Replay with `py -B scripts/compare-battery.py --log tests/fixtures/ta-1168-vadc-5a8220e5.txt`.

The hold timer starts when the pair is captured and replaces the initial
120-second deadline. It requests power-off after about 15 seconds unless
a subsequent check or the display helper fails first. This RAM profile
leaves no log on the handset. The owner saw power-off about five seconds
after noticing the changed screen. Neither photo shows a warning, and
the cause of shutdown is unknown.

### USB stop comparison

With USB connected, RAM image `fe8d2e39` reached the welcome screen and
logged 41 complete records. No radio startup was requested. The BMS report
stayed at 4265.4 mV while VADC rose from 4285.5 to 4308.0 mV. The next
record was `OPENFLIP_WEB_POWER_STOP 2 4439400 1`. The normal guard ended
the run. The owner disconnected USB. This test did not exercise the new
firmware reader.

Both rows below use the final complete record's references for an **offline
estimate** of the following BMS code. No VADC value was logged at either
stop. Differences are estimates minus the preceding VADC, in mV.

| RAM build | Reported stop | Older scale | Estimate using preceding references | Preceding VADC | Difference |
| --- | ---: | ---: | ---: | ---: | ---: |
| `0217baad` | 4410.300 | 4306.937 | 4273.905 | 4279.788 | −5.883 |
| `fe8d2e39` | 4439.400 | 4335.355 | 4303.254 | 4307.964 | −4.710 |

On the second run, code 14798 plus the offset gives 39374, compared with
the preceding VBAT RAW 39390. Its reference codes were 31127 and 37495.
The small difference supports investigating the conversion. It cannot
exclude an intervening voltage change. Neither estimate changes the
4.400 V guard or the 4.375 V charger setting.

Replay each local log with `py -B scripts/compare-battery.py --usb-stop`
followed by `out/review/wifi-probe-20270101-184531.txt` or
`out/review/wifi-probe-20270101-190841.txt`. The offline test in
`tests/test_voltage_pair.py` retains the numerical inputs for both stops.

## Reference calibration in the Wi-Fi RAM build

The [original mainline submission](https://lists.openwall.net/linux-kernel/2023/07/31/1367)
already used 300 µV per count for both boot OCV and live FIFO data in
2023. It described basic readout and gave no rationale for 300. This
project moved from a downstream driver with a different scale to that
mainline implementation. Qualcomm's separate Android driver applies both
reference calibration and a further compensation step.

Wi-Fi trial `9e05f9ea` wired three IIO inputs to the BMS in the
diagnostic device tree. That version read REF_625MV, VBAT_SNS and
REF_1250MV once per FIFO update after publishing the original voltage.
The [integer conversion](../board/nokia-beatles/cover-driver/openflip-bms.h)
uses the original FIFO count and Qualcomm's 97656/1000 intermediate
scale. It omits temperature compensation. Intermediate rounding can
differ by a few µV from the direct ratio in the offline Python replay.

The read-only `openflip_sample` attribute feeds the USB monitor. Its
record contains a sequence, source, age in ms, acquisition duration in µs,
raw BMS, VBAT, low and high reference codes, estimated BMS µV and VADC µV.
Source 0 is boot OCV, 1 a complete FIFO capture and 2 unavailable or invalid.
The diagnostic build also reported 3 during conversion. Only compare
source 1 once per sequence.
Age measures time since software started collecting that record. The
averaged FIFO and sequential VADC conversions are still asynchronous.
Suspend, resume and read failures invalidate the previous capture.

The USB log `out/review/wifi-probe-20270101-193136.txt` captured two
updates on that build. The second triggered the original 4.400 V guard.

| FIFO count | Original (V) | Reference conversion (V) | Paired VADC (V) |
| ---: | ---: | ---: | ---: |
| 14629 | 4.388700 | 4.253865 | 4.261227 |
| 14698 | 4.409400 | 4.273893 | 4.277721 |

In the updated Wi-Fi RAM profile the [driver](../board/nokia-beatles/cover-driver/openflip-bms.inc)
publishes each complete capture atomically. Both `voltage_now` and
`health` use the reference conversion for fresh FIFO samples. The
initial boot OCV still uses 300 µV per count until the first update.
Other profiles without the IIO channels retain the upstream conversion.
The trial keeps the separate VADC check, 4.400 V ceiling and 4.375 V
charger setting. Both measurements use the same PMIC, so agreement tests
consistency and does not establish absolute accuracy.

The trial rejects readings aged 90 s or more (observed update interval
53–54 s), acquisitions over one second, reference codes or spacing more than
320 counts from nominal, and disagreement above 25 mV. These are trial
checks, not manufacturer tolerances. Missing or invalid readings stop the
test. There is no fallback to the original multiplier for failed FIFO data.
Run `python3 -B tests/test_voltage_pair.py` to replay both captures and
exercise the live guard against missing, malformed and out-of-range data.

### Handset verification

Wi-Fi image `ccc5a011` published the first two live readings below in
`OPENFLIP_VADC_LIVE`. Both match the corresponding kernel captures in
`OPENFLIP_BMS` (local log `out/review/wifi-probe-20270101-194417.txt`).

| FIFO count | Previous formula (V) | Published (V) | Paired VADC (V) |
| ---: | ---: | ---: | ---: |
| 14654 | 4.396200 | 4.260186 | 4.268133 |
| 14714 | 4.414200 | 4.278606 | 4.280958 |

The second count would have crossed the old software threshold with the
original multiplier. Setup continued with the calibrated reading and the
same 4.400 V guard.

Later in that run the fifth capture took 64.785 ms. Both channels reported
4.274658 V, but the former 50 ms acquisition limit marked the sample
unavailable and ended the trial with status 5. The current one-second
acquisition limit leaves the voltage ceiling and agreement checks unchanged.

The boot OCV used the original multiplier at first, so a charged battery could
stop a run before the first calibrated reading. One boot stopped at 4.402800 V
(count 14676). The driver now reads the references at probe and converts the
boot OCV too. On the next boot count 14687 read 4.268646 V, with VADC at
4.288605 V. The original multiplier gives 4.406100 V. If the references can't
be read, the boot OCV keeps that higher scale.

Every OpenFlip build accepts up to 4.405 V on both channels, the owner's choice
so that the phone works while plugged in. The limit is in `native/power.h` and
`openflip-bms.h`. The charger setting stays at 4.375 V.

### When the gauge goes quiet

Two runs ended with status 5 because no FIFO update came for 90 s, both near
4.34 V while charging (counts 14925 and 14913). The cause isn't known. Once a
sample is 60 s old, the driver measures VBAT_SNS through the ADC instead, with
the same references, limits and freshness bound, until the gauge returns. Those
samples have source 4 in `openflip_sample`. They have no second channel to be
compared with.

Two ten-minute runs on the phone ended normally with this. The gauge went quiet
in both, 12 and 9 samples came from the ADC at 4.336 to 4.363 V, and no sample
was older than 65 s.

## What OpenFlip can read

The [base config](../board/armv7/linux.config) and resolved handset config have `CONFIG_POWER_SUPPLY=y`, `CONFIG_BATTERY_PM8916_BMS_VM=y` and `CONFIG_CHARGER_PM8916_LBC=y`. The previous config loaded the latter two as modules. Changing driver linkage does not change the properties they implement. The [Kconfig entry](https://github.com/gregkh/linux/blob/v6.18.71/drivers/power/supply/Kconfig#L715-L725) enables voltage monitoring. The build verifies the original [Linux v6.18.71](https://github.com/gregkh/linux/blob/v6.18.71/drivers/power/supply/pm8916_bms_vm.c) source before applying the OpenFlip overlay.

| Reading | Meaning on 6.18.71 |
| --- | --- |
| `status` | The [BMS](https://github.com/gregkh/linux/blob/v6.18.71/drivers/power/supply/pm8916_bms_vm.c#L67-L111) maps external supply presence to Charging or Discharging. It does not establish actual battery current, charge phase or completion. |
| `voltage_now` | Initially copied from the boot OCV register. On each successful [FIFO update](https://github.com/gregkh/linux/blob/v6.18.71/drivers/power/supply/pm8916_bms_vm.c#L114-L136), upstream multiplies the last of two samples by 300 µV. The Wi-Fi RAM profile uses the reference conversion above for live samples. |
| `voltage_ocv` | The last open-circuit voltage (OCV) register reading at probe or resume. The getter returns `-ENODATA` once the elapsed monotonic seconds exceed 180. Re-reading it does not refresh it. A close/reopen event alone does not establish system suspend. |
| `health` | Comparison with design voltage bounds. It does not measure usable capacity. |
| `capacity`, `charge_now`, `current_now`, `temp` | Absent from this BMS driver's property list. The [LBC](https://github.com/gregkh/linux/blob/v6.18.71/drivers/power/supply/pm8916_lbc.c#L128-L178) exposes online state and charger settings. Its current setting cannot be integrated as measured current. |

The upstream [resume path](https://github.com/gregkh/linux/blob/v6.18.71/drivers/power/supply/pm8916_bms_vm.c#L258-L282) updates the timestamp and cached OCV without checking the register read result first. The new OpenFlip overlay uses 16-bit register buffers and expires OCV on resume read failure. The standard voltage path still lacks the downstream FIFO filtering described below.

## Board data already present

The [pinned DTB](../board/nokia-beatles/inputs.sha256) matches the [published battery node](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/devices/nokia-beatles/qcom-msm8905-nokia-beatles.dts#L2376-L2384). The BMS and LBC reference the same `simple-battery` node via `monitored-battery`. The BMS also names the LBC as its supply. [RAM image preparation](../scripts/phone-probe.sh) adjusts the unused CPU nodes and retains this battery data.

* The DTB specifies 1,500,000 µAh and 5,850,000 µWh design totals, with design voltage bounds of 3,400,000 to 4,400,000 µV.
* Reading `/battery/ocv-capacity-table-0` from the DTB gives 31 descending voltage/capacity pairs, spanning 4,380,000 to 3,000,000 µV. There is one temperature curve at 25 °C. Its low end extends below the design minimum. The curve is neither a discharge target nor a set of charger limits.
* The [6.18 power-supply helper](https://github.com/gregkh/linux/blob/v6.18.71/drivers/power/supply/power_supply_core.c#L1109-L1174) can interpolate such a table. The BMS driver does not invoke the helper or advertise `POWER_SUPPLY_PROP_CAPACITY`. Merely providing the table cannot create a live gauge.

## Where the old percentage came from

OpenFlip [pinned the BMS module](../scripts/phone-sources.py) from Bananarchy's [prebuilt power drivers](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/prebuilt/kernel-6.12.1-msm8916/power). The decompressed driver in the separately pinned postmarketOS ARMv7 6.12.1-r5 APK has a different digest. The Bananarchy module advertises a `screen_off` parameter and its ARM relocations contain three calls to `power_supply_batinfo_ocv2cap` with a temperature argument of 20. These match the downstream status, capacity and change-notification paths.

The [msm8916 kernel tag](https://github.com/msm8916-mainline/linux/blob/v6.12.1-msm8916/drivers/power/supply/pm8916_bms_vm.c) already contained an estimated OCV called `fake_ocv`. Its FIFO algorithm applied a voltage offset and direction-dependent changes. Bananarchy [built from that tag](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/scripts/build-kernel-audio.sh) and changed the estimator. Applying the BMS hunks in [0004](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/patches/kernel/0004-msm8909-power-battery-wifi-audio-pm.patch), [0006](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/patches/kernel/0006-msm8909-battery-wifi-gpu-power.patch), [0007](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/patches/kernel/0007-msm8909-bms-fifo-wifi-policy.patch), [0012](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/patches/kernel/0012-msm8909-standby-wifi-wcd-panel-ldo-bms.patch) and [0016](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/patches/kernel/0016-msm8909-bms-lbc-reconnect-status-fix.patch) in order gives the following behaviour.

1. Accept raw codes greater than 8,000 and at most 16,000. Convert each by integer division of `raw × 292969` by 1,000 to get µV. The boot and resume conversion substitutes 3,700,000 µV for invalid codes. That fallback is synthetic. At probe, a valid first FIFO entry overrides the initial OCV estimate with its converted voltage plus 12 mV.
2. On a FIFO interrupt, average the valid entries from the two samples, skipping an empty valid set. Without external power the target is that mean plus 12 mV. With power, the driver consults LBC state. Charge completion targets at least the design maximum. Fast or trickle charging subtracts 60 mV through 4.15 V, tapering linearly to zero at 4.35 V. Otherwise the mean itself is the target.
3. Reset the estimate to the target when uninitialized or more than 150 mV away. Otherwise close one sixth of an upward gap or one eighth of a downward gap per update. Bound each step to 1–15 mV without overshoot and cap the result at the design maximum. Resume reseeds the estimate from OCV. The optional screen-off mode also refreshes it on leaving its measurement state after a valid read.
4. Pass that estimate and a fixed 20 °C to the [kernel conversion helper](https://github.com/msm8916-mainline/linux/blob/v6.12.1-msm8916/drivers/power/supply/power_supply_core.c). It selects the closest temperature table, here the only 25 °C curve, interpolates between adjacent points and returns the endpoint outside the table. The reported `voltage_ocv` is the separate cached hardware reading. Reading it would not reproduce the filtered estimate.

## Display decision and validation

This section was written for the RAM test kernels and led to the [model above](#the-percentage-in-the-handset-kernel).

[OpenFlip's reader](../native/power.c) keeps these fields independent. Preserve `POWER_UNKNOWN` for missing capacity and the [shell's unknown indication](../native/shell.c). Show supported status and voltage separately. A direct voltage-to-percent conversion would conflate loaded voltage with OCV. Even the raw scales differ. For example, a synthetic raw code of 12,800 gives 3,840,000 µV upstream and 3,750,003 µV downstream. That difference alone is larger than several adjacent table intervals. It does not establish which conversion is accurate for this battery.

A **labelled estimate** is possible in principle. Before displaying it, validate the actual voltage scale against a reference, check OCV freshness and validity after genuine suspend, and compare a read-only candidate against independent charge measurements across representative loads, battery condition, temperature and supply transitions. Include missing data, invalid codes, failed reads, stale OCV, reconnects and reboots. Define acceptable error and fallback behaviour before testing. With no trustworthy sample, retain unknown. Keep any experimental estimate separate from charging, shutdown, update and flashing decisions.

## Native display and offline checks

The [display formatter](../native/power.c) uses a valid driver-supplied
`capacity` in the range 0 through 100 when available. Otherwise the Home
badge shows `voltage_now` rounded to hundredths of a volt. Device Info
rounds the same raw reading independently to the nearest millivolt and
keeps `--%` when capacity is missing. It never substitutes the OCV register
or the charger voltage limit for battery voltage.

The [TA-1168 checkpoint](handset-boot.md) recorded 4,349,700 µV, USB online
and a 540,000 µA current limit. Replaying those values in the offline test
produces `4.35 V` on Home and these three Device Info rows.

```text
Battery --% / 4350 mV
USB online
Charge limit 540 mA
```

A missing voltage leaves the voltage field unknown. Positive samples below the
design minimum produce `Voltage out of range`. Above the design maximum,
Device info shows `Above design voltage`. The unrounded sample stays in the USB
report. The UI does not configure charge or discharge thresholds.
The source label uses the LBC `online` reading. When it is unavailable, a BMS
`Charging` status can indicate external power. Neither reading proves current
is entering the cell.

The reader also checks the optional LBC `constant_charge_voltage_max` setting.
The pinned Linux 6.18.71 `drivers/power/supply/pm8916_lbc.c` defines current
steps of 90 mA up to 1,440 mA and voltage steps of 25 mV from 4,000 through
4,775 mV. The display accepts each setting independently within those ranges
and steps. For example, a **synthetic** 4,400 mV limit paired with the recorded
current limit reads `Limit 540mA / 4400mV`. The checkpoint did not measure this
new field. The existing ten-field USB report still ends at `limit_ua`.

Run `python3 -B tests/power.py` for the [offline fixtures](../tests/power.py).
They cover missing and malformed attributes, explicit battery absence,
rounding, design bounds, charger steps, layout widths and wire compatibility.
The formatter does no I/O. The reader only opens known sysfs attributes
read-only. The existing [charging review](kernel-parity.md) remains
independent of the display.
