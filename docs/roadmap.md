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

**Next milestone.** Qualify the production display path, modem and audio on 6.18. Keep on-device testing in RAM before release. Measure the [A/B slot budgets](updates.md#slot-budgets) with complete images and test an untimed candidate on disposable media. Demonstrate restoration, automatic startup and rollback before relying on persistent storage. Then test charging, wake, network registration and a real two-way call with WebKit stopped.

## What must work

| Step | Required evidence |
| --- | --- |
| 1. Rebuild and simulate | Linux, an early initramfs and a Buildroot system boot on two emulated Cortex-A7 cores with 512 MiB. Verify systemd, D-Bus, memory controls, both display sizes, keypad interaction and call interruption. Repeat from an empty cache before tagging. |
| 2. Recover and boot one phone | Record the exact TA code, original firmware, boot chain, partition sizes and carrier. Verify private backups, including radio calibration. Demonstrate a route back to stock. Bring up an OpenFlip kernel and board description with read-only storage first. Check USB and serial logs. |
| 3. Keep the phone reachable | Verify charging, battery reporting, keypad, lid, both panels, SIM registration, LTE data, Wi-Fi and two-way audio. Test native dialling, contacts, SMS, alarms, recents and notifications with WPE stopped. Verify the actual carrier's voice path including LTE-only operation where claimed. |
| 4. Finish Tools | Native Home, Camera, settings, stopwatch and phone functions work by keypad. Closing the lid stops main-display work. Reopening restores selection. Matrix, One Bit and Minimal retain identical controls. Verify saved photos, messages, contacts, settings and drafts across reboots. |
| 5. Browse with keys | Run the ARMv7 WPE host on demand. Start with [Wikipedia](web-handset-trial.md). Test search, bookmarks, site profiles, sign-in, scrolling, forms, zoom, back and cancellation. Support one active page. Confirm that incoming calls pre-empt a hung browser. No fake mouse. Use [WhatsApp Web](wpe-platform.md#whatsapp-on-the-ta-1168) for ordinary account linking, reading, keypad chat and session recovery on this handset. |
| 6. Update and recover | Prove the [signed A/B design](updates.md) fits measured eMMC space. Reject tampered, wrong-board and older bundles. Interrupt each stage of a kernel and root update. Automatically recover to the confirmed slot with contacts, SMS and settings intact. |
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
