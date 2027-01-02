# OpenFlip architecture

OpenFlip is a Linux phone with a native, keypad-driven interface. Web Apps and native Tools share the launcher and keypad conventions. The WPE runtime receives no phone privileges. The radio, call state, alarms and physical keys must keep working if a web page stalls or the entire browser is stopped.

## What runs today

The [handset test record](handset-boot.md) and [release criteria](roadmap.md) distinguish physical tests, virtual tests and proposed services. The current TA-1168 runs a development image from RAM. It cannot place a call or receive SMS.

```text
Build PC                                        TA-1168
Buildroot ARM toolchain, systemd, LVGL           Factory firmware and boot stages
Kernel, board DTB, drivers, early init                    |
            |                                  Diagnostic lk2nd waits for USB
            +--------- verified RAM image --------------->|
                                               Linux 6.18.71-openflip
                                                        |
                                               /init in RAM
                                               board, drivers, USB, storage
                                                        |
                                               systemd as PID 1
                                                |       |       |
                                              D-Bus  Phone1    LVGL shell
                                                               /        \
                                                      evdev keys     main or cover
```

* **Buildroot** constructs the toolchain and target userspace on the PC. It is never a running phone service. The hardware bring-up uses selected kernel, module, board and loader inputs from the Bananarchy port and postmarketOS. The OpenFlip userspace runs independently of KaiOS, Android and the Bananarchy distribution. Factory boot firmware and radio firmware remain device-specific dependencies.
* **The loader** accepts a RAM image containing the kernel, device tree and compressed initramfs. The currently installed diagnostic build forces Fastboot, which explains the wait at the earlier splash. An autonomous loader, a physical way back into Fastboot, a known-good child image and a tested recovery route are prerequisites for normal startup.
* **Linux and early init** supply process isolation, memory management, clocks, hardware drivers and the USB diagnostic channel. The [early init](../native/probe/init.c) checks the board and kernel and hands PID 1 to systemd. The 6.18 test has built-in drivers. The 6.12 control loads pinned modules. The normal RAM probe checks the [partition map](../native/probe/storage.c) through sysfs. In the compressed variant the kernel mounts a read-only SquashFS file from RAM as `/usr`. Neither test establishes an installed operating system.
* **systemd** starts the system bus through `dbus.socket` and `dbus.service`, then supervises [openflip.service](../board/nokia-beatles/units/openflip.service). A successful bus query precedes the shell. The timed image deliberately powers down on shell exit or failure. A production service needs restart and fault handling independent of call control.
* **[openflip-phone.service](../board/nokia-beatles/units/openflip-phone.service)** is ModemManager's only client. It owns calls, texts, contacts, SIM codes and mobile data, and keeps them in one SQLite file that the shell reads. Nothing transmits until the owner turns the radio on, except an emergency call. [Its page](phone-service.md) has the details. It was tested against a [simulated ModemManager](../tests/phone-modem.py) only, never with a modem.
* **D-Bus** carries typed requests, replies and events between services. It has no role in painting frames, transmitting audio samples or moving web page contents. The live bus check establishes connectivity.
* **The native shell** owns LVGL, skin selection, Home, Tools, timer, keypad focus and the cover. It reads events through [handset.c](../native/handset.c), draws RGB565 frames directly and uses [cover.c](../native/cover.c) for the second panel. There is no desktop session or X server. The current [power reader](../native/power.c) samples kernel battery and charger attributes every ten seconds. Its [settings, clock and sounds](phone-platform.md) come from the phone. A USB time sample sets the displayed time for this session only. No radio or network state is inferred from USB.
* **Development diagnostics** use a bounded USB status channel. A stalled PC reader must not hold up a redraw. The [Windows monitor](../scripts/watch-phone.ps1) accepts structured counters and optional display clock sync. This is separate from the system bus. It is not a general remote command interface.

The [foreground Web Tool trial](../webkit/README.md#test-the-foreground-process) is
isolated from normal handset images. The native shell and the sandboxed service
communicate over a local socket. A two-frame fixture has verified systemd activation
and key delivery under QEMU. The current handset image still shows an offline
page for Web Tools.

## Service ownership for 1.0.0

This is the OS service inventory. Only names already present as units are
implementation commitments. A responsibility can share a process with
related work. Keep privileges, hardware access and failure handling separate
where they matter. The current handset has a much smaller RAM test image.

| OS service | Lifetime | Scope and current state |
| --- | --- | --- |
| systemd | Boot to shutdown | Starts units, applies resource limits, supervises failures and shuts down. The development build has a time limit. |
| Device management | Boot and device events | Discover input, display, storage and radio devices. The lab image uses early init and kernel device nodes. Use udev rules where hotplug requires them. |
| D-Bus system bus | Boot, socket activated | Typed requests, events and access policy. Present in the RAM build. No frame or audio streaming. |
| System journal | During operation | Bounded volatile diagnostic logs, rate limits and crash reasons. Exclude account data, messages and SIM identifiers. |
| Filesystems and device storage | Boot, mount and eject | Read-only OS slot, writable user data and app profiles, removable storage, storage pressure and recovery. Persistent handset layout pending. |
| Time and alarms | Boot and wake events | RTC, trusted network time, timezone, alarm scheduling and wake. The shell [sets the clock from the mobile network](phone-platform.md#the-clock), simulated only. The USB display clock is insufficient for TLS. |
| Power management | Boot and power events | Read supply, thermal and charging state. Coordinate suspend, wake, low battery and shutdown. Kernel owns hardware limits. [Voltage verification is open](battery-gauge.md). |
| Native shell and input | Boot, event driven | `openflip.service` owns LVGL, both panels, keyboard focus, soft keys and lid policy. A single owner arbitrates native and web displays. |
| Lock, permissions and notification policy | Native core | Unlock and privacy decisions, notification routing, ringer and vibration, cover redaction. Restrict D-Bus and device access by user. |
| Qualcomm radio startup | Radio enabled | Bring up firmware and shared memory, transport and board-specific remote storage only as required. Preserve calibration. [Radio plan](radio-bringup.md). |
| Modem and SIM | Cellular enabled | Evaluate one ModemManager instance with QMI over QRTR for PIN, SIM state, registration, signal, calls, SMS and packet bearers. Current [connectivity profile](connectivity.md) is isolated. |
| Telephony | Boot | `openflip-phone.service` owns call state, dialling, answering, emergency handling and call history. [Written and simulated](phone-service.md). Incoming wake and a real modem are open. |
| SMS and local records | Inside the phone service | SMS delivery and receipts, contacts, drafts, call records and indexed storage across UI restarts. No per-screen daemons. [Written and simulated](phone-service.md#records). |
| Audio routing | With calls or media | ALSA and DSP paths for earpiece, microphone, speaker, headset, mute, ringtone and media interruption. The shell [plays the ringtones and alarms](phone-platform.md#sounds-vibration-and-the-torch), simulated only. Verify two-way voice separately. |
| Network configuration | Any active link | Select cellular or Wi-Fi, acquire IP addresses, set routes and DNS, handle reconnection and flight mode. One owner. Implementation pending. |
| Wi-Fi association | Wi-Fi enabled | Scans, credentials and reconnection via the candidate wpa_supplicant build. |
| Bluetooth | Bluetooth enabled | Pairing, reconnection, device trust and headset profiles. BlueZ is a candidate. |
| Location | On approved request | GNSS fixes, cancellation and position permissions. No background location by default. |
| Camera | On approved request | Own sensor and buffers, preview and capture, release resources on interruption. |
| Mail and calendars | When the shell asks, and a minute after | `openflip-mail.service`, started over D-Bus, is the only one that talks to mail and calendar servers. It keeps mails and events in SQLite, which the shell reads. [Written, and tested on a PC and in QEMU](mail.md#what-is-tested). |
| Spotify | While its tool is open or music plays | `openflip-spotify.service`, started over D-Bus, talks to Spotify and runs Spotify's own player, which it fetched from there. It pauses for calls and alarms. [Tested on a PC, in QEMU, and on a phone up to the sign-in](spotify.md#what-is-tested). |
| Files of every kind | While one is open or plays | `openflip-media.socket` activates an `openflip-media@.service`, and a second one for a song. A video has `openflip-film@.service`, which may use the video decoder. It gets open files from the shell, has no access to others or the network, and returns pixels, text and sound. [Works on the phone](media.md#what-is-tested). |
| Signal and Telegram | Once there is an account | `openflip-talk.socket` starts `openflip-talk.service` when the shell calls. It alone talks to them and writes the chats, which the shell reads. It asks the shell to wake or hold the phone for messages, and starts `openflip-calls` for a call. [Written and tested on a PC](messages.md). |
| Web host | On demand | `openflip-web.socket` activates one `openflip-web@.service` with sandboxed WPE helpers, isolated storage per tool and one bounded memory budget. [Trial status](browser-memory.md). |
| Search | One question at a time | `openflip-find.socket` activates `openflip-find@.service`, which looks up a place, an article or a train and ends. [Looking something up](web-tool-host.md#looking-something-up). |
| Updates and boot health | On request, scheduled check and trial boot | Verify signed device bundles, install inactive slot, confirm after health checks and roll back on failure. [Works in QEMU](updates.md#what-is-tested), not tried on the phone. |
| USB diagnostics | Development only | Bounded status and recovery transport. Keep debug access out of ordinary boots. |

## Three flows that determine whether the design works

**Incoming call during browsing.** The modem signals the phone service. The service requests a wake lock and ringtone, then publishes a call event. The shell reclaims the display and dedicated keys. A green key answers through the phone service. Audio routing switches to speech. When the modem reports the end, the service records the result and releases the wake lock. The browser may resume if it survived memory pressure. No step needed to answer waits for a website.

**Web tool launch.** Uber, Maps, Trains and the others open with a native start screen and share one WPE host with Browser. Each has its own list of sites, cookies and cache. The shell draws everything around the page, and also lists, questions and text entry. The host only sends pictures of the page and short messages. Back goes through the history and then to the start screen. After leaving, one hidden page can stay for 15 seconds. Opening another web tool drops it. Web content has no direct access to the modem, contacts or system bus. See [web tools](web-tool-host.md), the [WPE profile](../webkit/README.md) and [browser memory](browser-memory.md).

**Lid close and reopen.** Stop main-panel work, retain navigation state and switch to the outside screen. Matrix shows only rain and the revealed clock. The cover sleeps six seconds after its first completed frame. A volume key resets the timer or wakes the display. Reopening restores the main screen. The display timeout has been tested separately from whole-device suspend, radio wake and measured standby drain.

## Test boundaries

The desktop simulator checks navigation and visuals. The parity target boots the same Linux 6.18 ARMv7 kernel as the TA-1168. The independent QEMU control also runs with two CPUs and 512 MiB. Its `openflip-hardware.service` records a boot profile and `openflip-smoke.service` runs only in test mode. They exercise systemd, D-Bus, cgroups, LVGL and shutdown. A separate read-only guest verifies SquashFS and a volatile `/var`. Only the Nokia can qualify its charging, panels, keypad, radios, audio, camera, recovery and standby. QEMU user-mode JSC tests establish compiler correctness for the cases exercised, without a 512 MB system memory limit.
