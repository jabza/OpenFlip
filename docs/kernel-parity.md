# One kernel for QEMU and the Nokia RAM test

Append `board/nokia-beatles/linux-6.18.fragment` to `board/armv7/linux.config`
in a fresh output directory. Run ARM `olddefconfig` on Linux 6.18.71, then
check the concatenated request with `scripts/check-config.py`. Use the same
zImage and initramfs for both targets. QEMU supplies its own virt device tree.
The phone still needs the checked TA-1168 DTB with two usable CPUs, 512 MiB
of RAM and the original reserved regions. Upstream has no 2720 board target.

## Reproducing the first test

Run `bash scripts/dev.sh phone-parity` with the ARM SDK and base userspace already built. [The overlay](../scripts/parity-source.py) checks the exact charger driver source and removes only the instruction sequence that disables the charge timeout. Both targets run the resulting zImage. The upstream source remains unchanged.

On Windows `py -B scripts/boot-ram.py --parity` verifies the file offline. Only an explicit `--boot` starts the short RAM test. The native shell exits after 45 seconds, with a 60-second service limit. The control and cover images use longer sessions. The [first physical test](handset-boot.md#shared-618-kernel-checkpoint) returned to the installed loader.


1. In QEMU, check the kernel release, read-only RAM-backed SquashFS, systemd,
   UI self-tests and shutdown. No kernel modules are required.
2. On a supervised, timed RAM boot, check USB ACM reports, battery readings,
   the 240 × 320 display, keypad, lid events and power-off. Keep the pinned
   `/lib/firmware/nokia,beatles-gc9305-panel.bin` in the initial cpio so the
   built-in panel driver can load it before userspace starts.
3. Keep physical storage unmounted. The kernel still enumerates MMC and the
   RAM probe can inspect partition metadata. No remoteproc, modem firmware,
   Wi-Fi, Bluetooth or Adreno driver is needed for this test.

## Cover test

Run `bash scripts/dev.sh phone-cover` for the dedicated lab build. The only
extra kernel configuration is [the cover fragment](../board/nokia-beatles/cover-6.18.fragment).
It enables the DRM debug interface used to send panel commands. The same
lab kernel and initramfs must pass QEMU before a temporary handset boot.
The normal kernel omits that interface. Keep it out of release images.

The TA-1168 displayed the cover clock, slept, woke on a volume press,
returned to the main screen and opened Tools. See [the run record](handset-boot.md#shared-618-kernel-checkpoint).
The renderer validates the framebuffer layout and supports native RGB565
and expanded XRGB8888. Both paths have host fixtures.

## Hardware checks still required

- The reference DT uses QUP SPI at 25 MHz with one DRM panel. The built-in
  mux drivers do not create a second display. With no DT format override,
  `panel-mipi-dbi.c` requests RGB565. Move panel selection, reset, flush
  serialization and shared backlight control into the driver before release.
  Limit the userspace interface to fixed-size cover frames and sleep.
- The PM8916 LBC provides USB cable detection to both ChipIdea and the PHY.
  In Linux 6.18.71, `drivers/power/supply/pm8916_lbc.c` programs current and
  voltage limits and normally disables the charge timeout during probe. The
  OpenFlip overlay leaves the existing timer setting untouched. Read-only
  battery reporting does not prevent those writes. Review charging and
  thermal behaviour separately before unattended operation.
- QEMU cannot verify the Nokia clock tree, regulators, GPIO interrupts, SPI
  transfers or PMIC shutdown. Driver matches in `scripts/audit.py` only
  establish that compatible strings are present in the source.
