# TA-1168 cover driver RAM test

This is an isolated Linux 6.18.71 driver and userspace client experiment.
Normal kernel, DT and image selections are unchanged. The scripts build
and test local files only. Prior handset tests established the wiring with
the separate [diagnostic backend](handset-boot.md#shared-618-kernel-checkpoint)
and returned to the installed diagnostic loader. The private driver build also booted
on the handset and reported main-panel frames. No lid event was recorded in
that run. See the [subsequent power comparisons](battery-gauge.md#usb-connected-results)
and the shorter [WebKit RAM trial](web-handset-trial.md).

## Offline checks

From WSL, run `python3 -B scripts/cover-driver-check.py`. It checks the
OPENFLIP_BUILD ext4 mount and the existing panel, GPIO keys and timer-preserving
LBC source hashes. Inside a fresh temporary directory it shadows only the panel
and GPIO keys sources, inserts the hooks in those copies and uses a separate Kbuild
output directory with two workers. It runs host ABI, simulated route,
client integration and diagnostic framebuffer tests. It compiles both ARM
kernel objects and the client using the volume's Buildroot ARM compiler.
No full kernel link, DT or boot image is produced. Debugfs must be disabled.

## Dedicated image

From the OpenFlip Git checkout in WSL, run
`python3 -B scripts/cover-driver-build.py`. The prepared volume must already
contain the timer-preserving source, ARM tools, Buildroot SDK and runtime,
LVGL and the three [pinned board files](../board/nokia-beatles/inputs.sha256).
Missing files stop the build. There are no downloads. This path neither
uses nor updates the normal kernel and shell object directories.

The builder creates a private `cover-ram.*` directory on the verified ext4
volume and links a kernel with at most three workers. A separate session
directory holds a snapshot of project sources, the driver-only ARM shell,
frame tests, firmware, logs and QEMU-tested initramfs. For a client-only
iteration pass `--kernel-work` followed by the absolute private directory
printed at build time. The runner verifies the kernel and source fingerprint
before reuse. The work directory is retained for inspection.

The [DT overlay](../board/nokia-beatles/cover-driver/ta-1168.dtso) is applied
to a copy of the pinned binary. The validation script checks the phandle,
wiring and firmware hashes. It compares sorted trees to reject any change
beyond the two panel properties. The normal image builder then applies
the existing two-core exclusions. The boot image contains the merged tree.
It does not require an overlay-capable handset loader.

The main QEMU session uses the new ARM kernel and RAM filesystem on
`virt`, two Cortex-A7 cores, 512 MiB and no network. Two decompressor
checks cover the header and lk2nd load addresses. The runner checks the
final header, embedded bytes, timed power-off policy and absence of lab
paths before copying the image and SHA-256 manifest into
`out/nokia-beatles/cover-driver/`. The shell uses the normal five-minute
diagnostic interval with a 315-second systemd limit.
**This image is for a temporary RAM session only. Never flash it.**

## Offline Windows preflight

Run these commands from the checkout. They require no connected handset.

```powershell
py -3 -B tests/test_boot_cover_driver.py
py -3 -B scripts/boot-ram.py --cover-driver
```

The tests replace the transport with a mock. The second command reads the
dedicated image and manifest and prints `OPENFLIP_COVER_DRIVER_PREFLIGHT_OK`
on success. Only an explicit, separate `--boot` requests a RAM transfer.
Use the full option names. The older `--cover` option selects the lab
profile and has a different device tree.

The new preflight checks the ordinary RAM header and SHA-256 manifest,
the exact two-core merged DTB hash, the expanded 6.18.71 kernel's endpoint
and panel property markers, and the initramfs contents. It rejects the
debugfs path in either kernel or PID 1, unexpected modules and missing or
altered panel firmware. A different DTB hash requires review of the
overlay and CPU exclusions. These checks catch local profile mix-ups.
They do not authenticate the build or verify electrical behaviour.

## Why one driver

The reference [Nokia DT and firmware pins](../board/nokia-beatles/inputs.sha256)
and the successful [lab path](../native/cover.c) describe one SPI chip
select and one shared backlight. The DBI command lock alone cannot protect
a panel switch. The prototype serializes the entire switch, window,
pixel transfer and DRM callbacks. It blanks the normally white inner
glass with a complete black frame before switching. On return, the
next active DRM update repaints all 320 rows before relighting. Deferred
main damage is ignored while the cover owns the panel.

The cover needs the main panel awake, and both have one light. So the main panel
gets none while `/dev/openflip-cover` is open. The shell opens it before it wakes
that panel and closes it after the panel is off again. Otherwise the cover glows
for a moment before its picture and after it, as it did on the phone until
2 January 2027.

### Off and on again

Without power or after a reset both panels are white, and a new picture needs one
refresh and some time for the glass to follow. So the light waits 40 ms behind the
first picture. Without that wait the main screen flashed white each time it woke up.

While it's off the main panel has no power. From there it needs about 0.35 seconds to
its light by the waits in the code. It can also sleep by its own command and keep its
power, which needs about 0.2. That's off until somebody saw it work on a phone: with
commit `9bfef0f` every picture after the first sleep lay on its side, over what was left
of the old one. The settings were sent while the panel still slept. Now they follow once
it's awake. To try it, `echo Y > /sys/module/panel_mipi_dbi/parameters/screen_nap`, and
let the screen go dark and wake it a few times. What the sleeping panel takes from the
battery isn't measured either.

The gate requires the Beatles root and GC9305 panel as first compatibles,
the exact SPI node, 25 MHz, CS0, the 240 × 320 RGB565 layout, existing
reset and D/C pins and the 14-step backlight. Two additional properties
would be required on that panel node, both absent from the current DT.
They are `nokia,cover-select-gpios` on MSM8909 TLMM 13 active high and
`nokia,cover-reset-gpios` on TLMM 23 active low. The separate 49-byte
outer firmware must pass its pinned SHA-256 and the kernel's DBI parser.
Missing prerequisites leave the ordinary single-panel path in place.
GPIO acquisition or verification failures after opting in fail probe.

## Lid interlock

The pinned 6.18.71 `gpio_keys_gpio_report_event()` exits early on a failed
read, so the last cached input state can still say closed. The private
[GPIO keys extension](../board/nokia-beatles/cover-driver/beatles-hall.inc)
reads the two existing input descriptors directly. It acquires no additional
GPIOs. It checks the exact `/gpio-keys` layout and active-low TLMM lines
92 (`SW_LID`) and 36 (`SW_KEYPAD_SLIDE`). Both reads must succeed. Either
switch can indicate closure because some handsets only assert GPIO36.

Two matching live readings 20 ms apart are required before routing changes.
An interrupt on either switch invalidates prior readings, even when the
levels return to their original values between checks. The interrupt only
bumps a generation counter. Suspend, unbind, sensor errors, open contacts
or a changed generation prevent further cover draws. The panel rechecks
before switching, around initialisation, at frame transfers and at relight.
The initial wake has a six-second startup guard. After the first complete
frame lights up, the driver requests another check every 40 ms until a
fixed six-second deadline matching the shell's visible interval. A frame
that finishes transferring across the deadline is acknowledged only after
parking. SPI operations and scheduler delays can extend the physical
response time. This is a software interlock.

## Experimental client contract

Compile [native/cover.c](../native/cover.c) with
`-DOPENFLIP_COVER_DRIVER=1` for the new backend. The flag excludes the
diagnostic path at preprocessing time. Leaving it undefined retains the
existing lab backend. There is no runtime fallback between the two.

The driver client exclusively opens `/dev/openflip-cover` without following
symlinks or inheriting the descriptor on exec. It verifies a Linux misc
character device, then checks every field of
[GET_CAPS](../board/nokia-beatles/cover-driver/openflip-cover.h) against
version 1, 240 × 240, DRM RGB565 and 115200 bytes. Failure leaves the
cover unavailable. Open reports 3 for an existing lease, 14 for an open
failure, 15 for a device mismatch and 16 for unsupported capabilities.

Opening and querying have no display effect. With the main DRM pipe
active, submit one tightly packed little-endian frame per write. The
first write verifies the switches before switching panels. Later frames
cannot extend the deadline. Explicit SLEEP, sensor loss or timeout parks the
mux on the main display with the light off. The shell calls
`cover_draw(NULL)` at sleep. The client retains the parked lease until
lid-open or a new volume wake. A frame following explicit sleep closes the
old lease and rechecks the new one. A failed or partial write closes the
lease immediately, without sending a tail or retrying. On lid-open the
shell closes the client and repaints the main UI. The interface accepts
no display commands, offsets, firmware uploads, brightness levels or GPIOs.

[The offline integration test](../tests/cover-driver-client.c) routes client
syscalls through the real open, ioctl, write and release callbacks with fake
SPI, Hall, backlight and GPIO operations. It checks frame bytes, byte
swapping, invalid descriptors and capabilities, short writes, timeout and
lease renewal. The runner also checks the ARM client object for accidental
references to the lab device paths.

## Release blockers

- Verify the private link between the built-in GPIO keys and panel drivers,
  exact DT child mapping and polarity on hardware. Check lid bounce during
  SPI writes, GPIO36-only closure, suspend and unbind. Confirm the new
  misc node appears and the display returns to the main UI on reopening.
- Review the DT binding, backlight ownership, suspend, teardown and fault
  handling. Sleep here parks the panel while DRM retains its power rails.
  Measure standby draw and timing before deciding on a power policy.
- Test concurrent DRM damage, process termination, suspend and injected
  SPI/GPIO failures in a separate lab build. The synthetic test checks window
  sizes, blanking, wrong-route rejection, switch errors, generation changes,
  timeout across tick wrap, source loss and selected transfer failures. It
  cannot verify electrical timing, hardware readback or lock ordering.
