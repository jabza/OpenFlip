# First boot on an international Nokia 2720 Flip

For the current Wi-Fi and Browser build, use the [RAM-boot quick start](ram-boot.md).
The runs below document earlier profiles and their hardware results.

## Why Power can seem to restart the phone

The installed diagnostic variant has `LK2ND_FORCE_FASTBOOT=1` and
`lk2nd.no-display` in [its build](../scripts/phone-loader.sh). The earlier
KaiOS splash can remain visible while Fastboot waits. In the pinned
[lk2nd menu](https://github.com/msm8916-mainline/lk2nd/blob/cf45aefd22d744b2bf9b39455afae697ce430063/lk2nd/device/menu/menu.c#L137-L146)
the first selection is Reboot. The Power key invokes the selection.
A tap can restart the loader. Do not navigate that invisible menu blindly.
A RAM session ends on reset. The logo alone does not identify the running
software. The diagnostic build is unsuitable for a normal release boot.

## Kernel-managed cover trial

This temporary TA-1168 boot used a 10,688,512 byte image with SHA-256
`4323451f9cdac77ebcc0fa79f7f79353cca797e1fe2043b76e9b64941d292d46`.
The Windows preflight verified the merged two-core DTB and the diagnostic
loader accepted the image in RAM. The 146 USB records from 300 to 10 seconds
remaining identified Linux 6.18.71-openflip, systemd and read-only SquashFS
on /usr. Storage matched all 33 partition entries. The final record showed
4,362 main-panel frames, zero missed USB reports and no lid events or key
presses. This confirms startup and main display activity only. The earlier
cover and volume wake results below apply to the lab backend.

[Battery readings above the design maximum](battery-gauge.md#earlier-usb-voltage-warning)
interrupted this older test. The [paired USB comparisons](battery-gauge.md#usb-connected-results)
did not reproduce the 4.482 V report. The actual peak remains unverified.
The newer [WebKit RAM test](web-handset-trial.md) checks both voltage
paths and explicitly activates the inner panel.

## Shared 6.18 kernel checkpoint

The TA-1168 booted image SHA-256 `9162ba29565bf78f4b4c6a79d233d1ed325094579a13b0097549fb22f17985dc` (10,713,088 bytes) with the same zImage and initramfs used by the QEMU test. The kernel identified itself as `6.18.71-openflip`. The USB monitor reported systemd, read-only `/usr`, a 33-partition match and 91 completed frames. The PMIC reported charging, USB online, 4,349,700 µV and a 540,000 µA limit. Capacity and temperature were unavailable. The snapshot is not a battery qualification.

The 45-second test returned automatically to the installed diagnostic loader. This run verifies main-screen software draws. It does not verify visual output, keys, the outer panel, daily charging, mobile service or autonomous boot on this kernel. Use [kernel parity](kernel-parity.md) to reproduce it.

A subsequent five-minute cover test used image SHA-256 `71eebef69f4411b6fc0d16a5ea5afc868103c7dbba42e7a5dec220e71f88edda` (10,811,392 bytes). The TA-1168 ran the 6.18.71 lab build with systemd, read-only `/usr` and a matching storage map. The owner confirmed the cover clock, volume wake and Tools after reopening. USB reported two lid transitions and two key presses. Both cover runs reached 123 frames before sleeping. The original eight-second setting felt shorter on the handset. The new target is six seconds from the first completed draw, renewed by either volume key. The session returned to the installed loader. The lab image requires debugfs for panel switching.

The next 6.18.71 image (`22d6730fa90d1ec2465e2f388cbfc0c17aa4621a8c2ef3399b7e506379edf43c`) used the six-second timeout. USB showed the lid close, volume event, 92 completed frames before sleep and return to Main. The owner confirmed that the cover slept, woke on volume and returned to the main display on opening. Fastboot identity matched again afterwards.

The [read-only backup](preservation.md) completed two independent passes over 22 selected partitions totalling 1,044,890,624 bytes. The resulting files passed local checksum checks. Compared with the pre-unlock set, fsc, fsg and recovery were identical. The active modemst1, modemst2 and persist copies differed. Both sets are retained. No cache or userdata was collected.

## Verified development path

The international TA-1168 has a diagnostic lk2nd in its boot partition. Earlier work changed the boot partition and the owner unlocked the handset. The previous stock system and recovery partitions remain in place. The Bananarchy board port supplies the bring-up kernel, DTB, panel data and loader support. OpenFlip supplies the systemd userspace and interface. The Bananarchy distribution was never installed.

Repeated USB RAM boots reached OpenFlip, the 240 × 320 display and the keypad. The 6.12.1 control build runs the LVGL shell under systemd, with a USB display-time sample and no persistent clock setting. The handset tests have exercised Home, Tools and animated rain. A five-minute session exits automatically. The KaiOS splash can remain visible when lk2nd is waiting for USB. Check for Fastboot **18d1:d00d** to distinguish that state from a KaiOS boot.

### Run another interactive test on this prepared handset

1. In Linux or WSL build the [development environment](development.md), run `make rootfs`, then `make phone-system`. The build checks ARM frames, systemd, D-Bus, and both RAM layouts before exporting the application image to `out/nokia-beatles/system/`.
2. On the prepared Windows host, `py scripts/boot-ram.py` checks the header and local SHA-256 manifest offline. The diagnostic loader reserves 524,288 bytes of the 26,165,248-byte boot partition. It advertises a 25,640,960-byte child limit. This is a size check only. **Never install a timed RAM image.**
3. With WinUSB bound to that Fastboot interface and the local PyUSB and libusb runtime in place, use `py scripts/boot-ram.py --boot`. The script checks the loader, panel, model and board before sending only a download and RAM boot. It expects PyUSB under `out/native-edl/.python` and `out/native-legacy/libusb-1.0.dll`.
4. Run `.\scripts\watch-phone.ps1 -SyncClock -TimeoutSeconds 60` in PowerShell. Check module failures, display, systemd, sync, frame rate, keys and switch counts. The one-time UTC sample is for display only, and the phone shows it in the time of the city under Settings, Time. The monitor can also run without clock sync.
5. On Matrix Home, the development build prints characters in place by default. Volume Up previews moving letters. Volume Down restores printing. These keys wake the outer display when closed. Check a lid close, the eight-second cover timeout, volume wake and return to Home separately. GPIO36 reports closure as an asserted `SW_KEYPAD_SLIDE` on this board. See the [board reference](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/src/bananarchy-daemons/bananarchy-lid.c). A successful switch count alone does not verify the outside LCD.

On the TA-1168 the first working cover build reported Main → Showing → Sleeping → Showing → Main, with two lid transitions and one volume press. The owner confirmed that the display lit twice. That build drew a still frame. The animated version shares the inner screen's 66 ms timer, routes updates to one panel at a time and stops the timer during cover sleep. Check that the frame count rises while Showing and stops while Sleeping.

The next hardware run used RAM image SHA-256 `9111691992ab35cab44e71a2ef694c5c1452850f608e492481e18c53ace7a915`. After panel startup, serial samples two seconds apart showed 15, 45, 75 and 105 cover frames. On reopening, the main panel returned to 14.8 frames/s. These are completed software draws. The owner independently confirmed visible movement and a clean top edge. The browser tests separately exercise the animated eight-second timeout, volume wake and reduced motion.

### Matrix clock and USB timing

The 1.0.0 visual baseline at `b983661` produced RAM image SHA-256 `610a7b8271f717015a10bb0e72dd089c7091f983c4a890780dd245a4b6e5975c`. On the TA-1168, Fastboot acknowledged the upload after 0.77 s and systemd reported a synchronised clock and the first Home frame at 6.45 s. The main display reached 14.8 draws/s by frame 90 with a longest reported interval of 71 ms in that sample. This run verifies a USB RAM boot only. Both screen layouts passed the separate ARM frame comparison.

The Matrix cover has the status bar of the other themes, and 40 × 26 character cells below it for rain and the time. The simulator compiles the same code. This checks on a PC how the rain writes the time, that enough of each number can always be seen, and that a number is gone before it changes:

```sh
cc -std=c11 -fsanitize=address,undefined tests/rain.c -o /tmp/rain && /tmp/rain
```

A freeze reported during early RAM sessions prompted a test with the USB monitor disconnected in software. The shell now skips a diagnostic sample when the host falls behind. On image `349011b13e6b789aa9cd5cb48b5ebcc1047c64245b3272075e9386c5ea167045`, the handset skipped 63 reports over more than two minutes, averaged 14.8 draws/s and recorded a longest frame interval of 81 ms. This test found no long stall. It does not establish the cause of the earlier freeze. Use `SkippedReports` and `MaxGapMs` to check subsequent runs.

On the full-screen cover build `ed35bd4febd5f251f8f865639d174207d349a436a19207caf3195ce64ac8f488`, Fastboot acknowledged the boot after 0.78 s. The first systemd report arrived at 4.53 s and the first report with a synchronised clock and a completed Home frame arrived at 6.50 s. All three timings start at launch of the host upload command with Fastboot already available. They exclude power-on and any time spent waiting for the PC. The owner confirmed the cover showed only the Matrix clock and rain. During the session the device counted six lid transitions and recorded a maximum frame interval of 1,151 ms. The timing samples do not isolate its cause.

The follow-up image `2f8d8d5d52b4ed53a704deda634f35595901b6b3864b26a86b6c6fa6ff014125` uses matching green stream heads and clock highlights. Each highlight starts dimming on the next step and disappears after 14–21 steps. The first synchronised Home frame was reported at 5.59 s from the host command. The main screen reached 14.8 draws/s. To check the fade, follow one symbol as a stream crosses a digit. The symbol should start at the brightness of that stream’s tip, then dim every time its column advances.

In that run the first cover draw took 1,075 ms. After startup, the counter rose from 15 to 45, 75 and 105 at two-second intervals. It stopped at 121 during sleep. The reported average includes the first draw. Use the difference between successive samples to measure steady animation.

The diagnostic loader waits for a host command and leaves the earlier splash visible. A separate OpenFlip-branded diagnostic lk2nd ran in RAM. Fastboot re-enumerated as `openflip-beatles-diag` and reported the same board, panel and virtual boot split. The phone then booted the firmware inventory image. At timeout the installed diagnostic returned automatically. The earlier factory splash and independent cold startup are separate checks.

### Storage tests

On the TA-1168, RAM image SHA-256 `1dc749ff63cfa4d84cb7dedbbe6a20da9185a356380e6e4e6ffac7dbf6fff353` reported `OPENFLIP_STORAGE MATCH 7634944 33 0`. The probe checked `mmc0` through sysfs. Capacity was 7,634,944 sectors of 512 bytes. All 33 partition indices, labels, starts and lengths matched the [recorded map](../board/nokia-beatles/ta-1168-22.01.17.02.csv). The probe opened no raw device and wrote nothing to eMMC. After the session expired, `py scripts/boot-ram.py --check-loader` confirmed automatic return to diagnostic lk2nd.

A separate 13,490,176-byte RAM image, SHA-256 `82aecfed52020caa0c71e8396aa0417e010212c508118e9af35f2fe860ad6e0f`, mounted `/usr` read-only through a loop device backed by a SquashFS file in the initramfs. The USB monitor reported `ReadOnlyUsr=True`, `Systemd=True` and the same storage match. Clock sync took 7.830 s from the host command. At frame 90 the shell reported 14.8 draws/s and a maximum gap of 72 ms. See [build and replay instructions](development.md#read-only-storage-tests).

The optional firmware inventory image `f17dbd790e55a7863642361fed32fd13b5e4618ecd2177cf6c8212097b247668` ran with systemd on the 6.12.1 control kernel. It reported 88% battery and found MBA, 18 of 18 required modem segments, 7 of 7 required WCNSS segments and the WLAN calibration file. The two read-only mounts and cleanup succeeded. The test did not start the radio or access the SIM.

Both saved partition tables and all ten private recovery checksums passed revalidation. Restoration, automatic OpenFlip startup and a persistent installation remain untested. Keep the private original backup and calibration files.

## Original stock observations

**Development handset.** The original private backup predates the owner's unlock. Repeated live reads on the TA-1168 confirmed `is_unlocked=1` and `is_tampered=0`. Other bytes in the first sector changed between sessions. Leave `devinfo` alone, including during boot restoration.

The [Bananarchy project](https://bananarchy.top/index.html) reports testing the 2720 Flip. An [independent early port report](https://www.reddit.com/r/flipphones/comments/1xpe92x/i_have_not_been_capable_of_waiting_for_official/) also shows the phone running Bananarchy. Neither identifies this exact TA and firmware combination. The [project changelog](https://code.luxferre.top/luxferre/bananarchy/src/branch/master/CHANGELOG.md) explicitly mentions TA-1175. [lk2nd's USB boot interface](https://github.com/msm8916-mainline/lk2nd/blob/main/Documentation/boot.md) is available after the secondary loader starts. Its availability on other installations does not establish that stock KaiOS provides it.

**TA-1168, stock firmware 22.01.17.02.** [Component tests](handset-tests.md) have run over USB under the stock Linux kernel. The standard ADB bootloader request returned to KaiOS on this device. Windows saw ADB again and no Fastboot interface. The production ADB daemon declines administrator mode. Its shell cannot read boot or recovery. This does not establish the state of every possible boot mode. The references below use [Bananarchy commit 8b7d5d1](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5). Its [release list](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/README.md) identifies `bananarchy-nokia-beatles-b0101-firegoat.zip` as a verified **beta**. That report does not establish a reversible boot path on a particular stock handset.

The [reference guide](https://bananarchy.top/guide.html) lists the international Nokia as `nokia-beatles`. An ADB recovery request switched this TA-1168 to a confirmed Qualcomm USB 05c6:9008 interface. The first Windows inventory showed [Code 28](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/cm-prob-failed-install) and no matching Windows Update driver. A recovery USB ID alone says nothing about whether a programmer is accepted, the stock bootloader is unlocked or a particular kernel can run.

## Observed recovery path

On 1 January 2027, usbipd-win 5.3.0 connected the 9008 interface to Ubuntu WSL. The Windows firewall exception was restricted to the WSL virtual adapter and the current guest address. The address can change when WSL restarts. The temporary USB registration was removed after the test.

The handset accepted the signed Nokia Beatles programmer in RAM. The client requested read-only eMMC access. Both GPTs passed CRC and consistency checks and matched the 33 measured entries. The limited recovery set contains both GPTs, boot, recovery, devinfo, modemst1, modemst2, fsc, fsg and persist. All ten files matched independent reads from the phone and the saved SHA-256 manifest. The user area, personal files and stock system were excluded. The handset restarted into the original firmware. No restoration or persistent change was attempted.

Use `python scripts/verify-phone-backup.py --recovery-dir PATH` to verify a private folder offline. The complete recovery set is 96,455,168 bytes. Keep the folder outside source control. Hashes detect changes against this manifest, which must itself be kept private and trusted.

The pre-unlock backup reports **locked**. The stock boot and recovery headers both specify 2,048-byte pages and kernel, RAM disk and tags addresses of `0x80008000`, `0x81000000` and `0x80000100`. The original boot payload contains 46 distinct chipset/board/PMIC combinations, including the diagnostic's exact tuple. This establishes format compatibility only. No supported stock temporary boot route was established. A signed recovery programmer and a trusted operating system image are distinct requirements.

The running device reports SoC 331, platform QRD version 65536, subtype ID 0 and PMIC model 65549. Both saved images contain a matching MSM8905 QRD SKUB description among their 46 appended device trees. The actual factory tree selected at boot was not exported by this kernel.

## Before attempting a boot

1. Record the TA number, region, firmware build, SIM configuration and existing bootloader state. Keep serial numbers and radio IDs private. The [loader mapping](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/flash-edl.py#L58-L82) distinguishes international `Nokia_beatles` from the US `Nokia_bts_us`. The [changelog](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/CHANGELOG.md#L47) mentions TA-1175. This is not a compatibility list for all TA variants.
2. Before a persistent change, preserve the partition tables, radio calibration, boot state and any partition to be overwritten. For the development handset, skip personal files and a full system copy. Keep the recovery material private, verify sizes and hashes against a second read and document a supported restoration route. The [reference backup list](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/flash-edl.py#L1159-L1195) includes `fsc`, `fsg`, both `modemst` partitions, `persist` and selected boot partitions. Its primary GPT read covers only the first 16 KiB. It can skip missing entries and reuse existing files. Check the entire table and the secondary copy separately. For an existing full raw image, the optional [offline verifier](../scripts/verify-phone-backup.py) validates both GPT copies and can compare two files. It never opens a handset.
3. Check each extracted reference image against the [six recorded SHA-256 values](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/scripts/check-rebuild.sh#L609-L614). These cover individual files, not the complete archive or a signed OpenFlip release. The [packaging script](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/prepare-release.sh#L110-L127) includes the display loader and standalone boot image for Beatles. The [diagnostic loader](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/scripts/build-lk2nd-beatles.sh#L16-L22) is a separate build.

## Choose the least invasive available path

- **Stock or unknown boot chain.** Stop at identification if no supported temporary boot is available. The [manual, methods B and C](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/MANUAL.md#L84-L103) assumes a working lk2nd environment. A USB connection or a microSD card alone does not establish that capability.
- **Already authorised temporary boot.** Prefer a RAM-only diagnostic when the existing bootloader explicitly supports it. The [port notes](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/bootloader/lk2nd/README.md#L123-L192) report a chain-loaded diagnostic with working USB, framebuffer and final DTB inspection. A separate debug kernel transfer was accepted but produced no userspace USB. Verify the actual boot stage reached. A transfer acknowledgement or splash alone is insufficient.
- **Compatible lk2nd already installed.** The manual describes removable `pmOS_boot` discovery before internal storage. Prefer a dedicated test card with an explicit Beatles DTB, matched kernel and RAM-only initramfs. Check the selected boot source first. Keep internal filesystems unmounted and disable repair, migration and installation. Require an identifiable OpenFlip userspace marker, a clean shutdown and a successful return to the original system with the card removed.

**Do not use the installer as a probe.** The [wrapper](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/flash-edl.sh) calls the [Python flasher](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/flash-edl.py#L1110-L1128). It can change boot state and overwrite boot, recovery and an optional lk2nd partition. A [fresh split install](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/flash-edl.py#L1278-L1357) writes cache, system and userdata. The legacy path overwrites userdata and can erase the stock system header. Its update mode presumes an existing compatible installation. Treat any persistent change as a separate decision.

## Two different device trees

The [Beatles loader notes](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/bootloader/lk2nd/README.md#L8-L30) document a stock bootloader crash when the QCDT entries lack the CPU nodes it expects. Check the [loader validation rules](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/bootloader/lk2nd/README.md#L235-L259) for the shared `0x14b` DTB, CPU nodes and GC9305 v2 panel stream. Linux separately needs [`qcom-msm8905-nokia-beatles.dtb`](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/devices/nokia-beatles/qcom-msm8905-nokia-beatles.dts). Compare final memory reservations, enabled CPUs, boot arguments and initramfs bounds after loader adjustments. Establish the reference kernel and board combination before trying the 6.18 port. Keep the first test independent of the modem and cover panel.

## RAM diagnostic

Build in Linux or WSL with `bash scripts/dev.sh phone-probe`. This needs the [development dependencies](development.md), device-tree-compiler, cpio and zstd (or Python 3.14). The [pinned inputs](../board/nokia-beatles/inputs.sha256) combine Bananarchy's known 6.12.1-msm8916 kernel and Nokia DTB with matching ARMv7 modules from the postmarketOS package. The virtual board continues to use 6.18 LTS.

The output `out/nokia-beatles/OpenFlip-nokia-beatles-ram-test.img` is a short-lived boot test. **Never install it in boot or recovery.** It lacks a normal root filesystem. Its initramfs mounts only virtual filesystems, starts the display and input probes, reports counters on USB serial and requests shutdown after about two minutes. The cover panel, radio and systemd are outside this test.

On a host with a supported temporary boot route, run `scripts/watch-phone.ps1` in Windows PowerShell. It looks for one Linux USB serial gadget (1d6b:0104). Disconnect unrelated gadgets with the same USB ID. Expect an OpenFlip splash, then a diagnostic screen. Check for `OPENFLIP_RAM nokia-beatles`, zero module failures, display success and key / lid counters that change on command. On the prepared TA-1168, verify return to diagnostic lk2nd. Use `-SelfTest` to exercise the monitor offline.

## Verify the Linux handoff

The first version reused the stock addresses. The pinned 6.12.1 kernel expands to 20,329,740 bytes starting at `0x80008000`. Its runtime footprint including BSS ends at `0x813c1258` exclusive, according to the matching System.map. That covers the entire old RAM disk. A 42,189-byte DTB at the old tags address would also extend into the kernel. Actual loaders can relocate either component, so this analysis applies to a loader using the declared addresses.

| Component | Old header | Revised RAM test |
| --- | --- | --- |
| Kernel | `0x80008000` | `0x80008000` |
| Device tree | `0x80000100` | `0x83000000` |
| Initial RAM disk | `0x81000000` | `0x84000000` |

The first fixed reservation in this DTB starts at `0x87a00000`. The revised header deliberately differs from the factory layout. It has booted through diagnostic lk2nd on the TA-1168. Direct stock-loader compatibility remains unconfirmed. The embedded kernel has both `CONFIG_ATAGS` and `CONFIG_ARM_APPENDED_DTB` disabled. The loader must place the DTB in intact RAM, supply the final initramfs bounds under `/chosen` and pass the DTB address in ARM register r2. Verify the effective addresses if a loader overrides them.

The diagnostic build runs two separate tests.

1. [The memory test](../tests/phone-handoff.py) runs the real handset zImage decompressor on QEMU VExpress A15, an ARMv7 machine with the same RAM base. It checks the entry address and r2, then compares the expanded kernel, DTB and RAM disk byte for byte. Restoring only the old RAM disk address in a test copy reproduced corruption. The revised image passed with `OPENFLIP_DECOMPRESS_OK`. This exercise stops before Linux initialises hardware. It does not simulate stock firmware or a Qualcomm loader.
2. The virtual Cortex-A7 board runs the same RAM filesystem under the virtual-board kernel. It requires `OPENFLIP_INPUT_OK`, `OPENFLIP_DISPLAY_OK`, `OPENFLIP_PROBE_OK` and clean poweroff. The physical USB and input checks run separately on the handset.

Only a live `OPENFLIP_RAM nokia-beatles` report from the development handset confirms that its kernel reached our initial userspace over USB.
