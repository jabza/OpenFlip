# One release target — OpenFlip 1.0.0

The first release is a usable tool phone on one documented international 2019 Nokia 2720 Flip variant. Each step below produces test evidence for that same release. Keep the PC simulator, stock-kernel tests and RAM diagnostic labelled separately as development builds. No intermediate public releases are planned.

## Current TA-1168 checkpoint

**WebKit.** The [offline Wikipedia trial](web-handset-trial.md) confirmed
visible rendering, physical scrolling and warm return on the TA-1168.
Next, verify [first run and Wi-Fi](wifi-handset-trial.md) on the handset, exercise the general Browser over
HTTPS, refine keypad navigation and then test WhatsApp. The
[interface review](interface-design.md) uses sample data.

**Power.** The [paired voltage runs](battery-gauge.md#usb-connected-results)
support retaining the current conversion and limits. The earlier 4.482 V
report remains unconfirmed. Timed browser tests check both channels.

Use revision `b983661` as the Matrix visual baseline for 1.0.0. The [handset tests](handset-boot.md) exercised both displays and lid wake on the 6.12.1 control. The shared Linux 6.18.71 build booted on QEMU and the phone. It reported completed frames, charging, USB, storage and a clean return from the timed RAM session. A second 6.18.71 lab run confirmed cover wake, the lid switch, main display and keypad. Release work includes a cover driver independent of debugfs, battery reporting and radio support.

**Storage checkpoint.** The [RAM tests](handset-boot.md#storage-tests) matched the internal eMMC capacity and all 33 partitions through sysfs. The phone returned to the diagnostic loader after the session. A separate run mounted a read-only SquashFS `/usr` from RAM. QEMU booted a complete read-only development root.

**Next milestone.** Qualify the production display path, modem and audio on 6.18. Keep on-device testing in RAM before release. Measure the [A/B slot budgets](slot-store.md#slot-budgets) with complete images and test an untimed candidate on disposable media. Demonstrate restoration, automatic startup and rollback before relying on persistent storage. Then test charging, wake, network registration and a real two-way call with WebKit stopped.

## What must work

| Step | Required evidence |
| --- | --- |
| 1. Rebuild and simulate | Linux, an early initramfs and a Buildroot system boot on two emulated Cortex-A7 cores with 512 MiB. Verify systemd, D-Bus, memory controls, both display sizes, keypad interaction and call interruption. Repeat from an empty cache before tagging. |
| 2. Recover and boot one phone | Record the exact TA code, original firmware, boot chain, partition sizes and carrier. Verify private backups, including radio calibration. Demonstrate a route back to stock. Bring up an OpenFlip kernel and board description with read-only storage first. Check USB and serial logs. |
| 3. Keep the phone reachable | Verify charging, battery reporting, keypad, lid, both panels, SIM registration, LTE data, Wi-Fi and two-way audio. Test native dialling, contacts, SMS, alarms, recents and notifications with WPE stopped. Verify the actual carrier's voice path including LTE-only operation where claimed. |
| 4. Finish Tools | Native Home, Camera, settings, stopwatch and phone functions work by keypad. Closing the lid stops main-display work. Reopening restores selection. Matrix, One Bit and Minimal retain identical controls. Verify saved photos, messages, contacts, settings and drafts across reboots. |
| 5. Browse with keys | Run the ARMv7 WPE host on demand. Start with [Wikipedia](web-handset-trial.md). Test search, bookmarks, site profiles, sign-in, scrolling, forms, zoom, back and cancellation. Support one active page. Confirm that incoming calls pre-empt a hung browser. No fake mouse. Use [WhatsApp Web](wpe-platform.md#whatsapp-on-the-ta-1168) for ordinary account linking, reading, keypad chat and session recovery on this handset. |
| 6. Update and recover | [Works in QEMU](updates.md#what-is-tested). On the phone, prove that a complete system fits the measured eMMC space. Reject tampered, wrong-board and older bundles. Interrupt each stage of a kernel and root update. Automatically recover to the confirmed slot with contacts, SMS and settings intact. |
| 7. Qualify 1.0.0 | Test the same candidate on real hardware, review the evidence below, document known issues and licensing, sign it and verify its installation and rollback. |

## Proposed acceptance run

These are initial release targets. The [stock-kernel measurements](handset-tests.md) cover individual components only.

- Record the candidate revision, kernel, device tree, modem firmware, TA code, carrier, battery condition and signal. Redact private identifiers from shared logs.
- Complete ten cold boots and 100 open/close cycles. No stuck or wrong panel, missed input or private message text on the cover.
- Place 20 inbound and 10 outbound calls with two-way audio. Include closed-lid standby, heavy web content, forced browser termination and a call after an eight-hour idle period. Any missed ring caused by OpenFlip blocks release. Exercise SMS delivery and alarm wake separately.
- Measure key-to-visible-response latency, time to first usable input, web launch and standby drain against stock under matching conditions. Aim for 95% of native key responses within 100 ms. Compare two eight-hour standby runs per system. Investigate regressions before signing.
- Run the [browser memory suite](browser-memory.md#handset-tests). Keep browser processes absent at cold boot. Prove that memory pressure can terminate web content without losing calls or restarting the shell.
- Recover from two failed trial boots. Validate both update directions on test media before repeating the failure cases on the device.
- Record emergency-call support separately through an authorised test facility. Never use live emergency numbers as test targets. Keep a working phone available during development.

GPS, Bluetooth, dual-SIM behaviour and regional carrier support need explicit results before being advertised. A passing virtual boot only qualifies the development platform.

## Device checklist

Versions were chosen on 31 December 2026: [Linux 6.18.71](https://www.kernel.org/) and [WPE WebKit 2.54.6](https://wpewebkit.org/release/wpewebkit-2.54.6.html). Revisit the kernel before its [projected end of support](https://www.kernel.org/category/releases.html) in December 2028.

### 1. Hardware research

- [x] Verify a private recovery copy of both partition tables, boot, recovery, boot metadata and device-specific radio calibration on the TA-1168. See [handset boot](handset-boot.md). Restoration remains untested.
- [ ] Assess [lk2nd](https://github.com/msm8916-mainline/lk2nd) and establish a recovery procedure for that exact handset.
- [ ] Compare the 6.12 board support with [6.18 development work](https://github.com/msm8916-mainline/linux/blob/wip/msm8916/6.18-rc6/arch/arm/boot/dts/qcom/Makefile). Record required drivers, firmware, patch origins and licenses.

### 2. Kernel bring-up

- [ ] Rebuild a pinned 6.18.y ARMv7 kernel and 2720 device tree from a clean environment.
- [x] Boot the RAM image repeatedly through diagnostic lk2nd and receive OpenFlip USB reports from systemd and the LVGL shell.
- [x] Verify USB, the keypad, both panels, lid events, the cover timeout and a volume wake on the TA-1168.
- [x] Match eMMC capacity and all 33 partition labels, indices and boundaries through sysfs on the TA-1168. The [storage tests](handset-boot.md#storage-tests) left the partitions unopened.

### 3. Base OS

- [x] Build a minimal systemd root filesystem with [Buildroot](https://buildroot.org/downloads/manual/manual.html) and boot it on the ARMv7 QEMU profile. Signed rollback is tracked in the [release criteria](roadmap.md).
- [x] Boot a read-only SquashFS root in QEMU and mount a read-only SquashFS `/usr` from RAM on the phone.
- [ ] Demonstrate automatic boot from storage, recovery and rollback with an untimed image.
- [ ] Confirm Wi-Fi, SIM detection, network registration and cellular data separately.
- [ ] Demonstrate native calls, SMS storage, audio and power events through a test client with WebKit stopped.

### 4. Graphics and input

- [ ] Launch a standalone Web App in sandboxed ARMv7 WPE, submit a form by keypad and reopen it after a browser restart.
- [ ] Test [WPEPlatform direct DRM/KMS](https://wpewebkit.org/blog/2026-10-06-wpe-platform.html) with Mesa/Freedreno and compare against Wayland with software rendering. Verify that LVGL can take over for a call even when WPE hangs.
- [ ] Navigate and enter text with the D-pad, softkeys, Back, digits and multi-tap. Check that returning restores focus.
- [ ] Compare the same scrolling list in LVGL and WPE. Measure the cost of keeping WPE warm and decide when to reclaim it.

### 5. Applications

- [ ] Launch and return Home from every app, including after a web process crash.
- [ ] Dial a saved contact and exchange SMS. Recover a draft after interruption.
- [ ] Persist settings and deliver missed-call alerts without exposing private text on the cover.
- [ ] Browse an external site, verify isolation from phone data and record per-app compatibility results in the project notes.

### 6. Performance and reliability

- [ ] Run the [browser switching and call tests](browser-memory.md#handset-tests). Confirm the phone stays responsive and can reclaim the browser's memory.
- [ ] Compare power-on to first usable keypress, lid wake and input latency with the stock baseline.
- [ ] Measure standby drain and reliable wake for calls, texts and alarms across repeated lid cycles.
- [ ] Test inbound and outbound calls, two-way audio, SMS and LTE-only voice on each claimed carrier. Track emergency calling separately through an authorised test facility.
