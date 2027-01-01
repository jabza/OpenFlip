# OpenFlip

OpenFlip is an internal project to replace KaiOS on the **2019 international Nokia 2720 Flip** with an independent Linux system built from open-source components. The phone should be usable with one hand, answer calls when the browser fails, and spend most of its time asleep with the lid closed.

OpenFlip pins an exact revision of the private shared ARM32 WebKit port and supplies the Nokia Buildroot configuration and native host. Evaluate JavaScript JIT and WebAssembly on the handset. Public releases and support for other devices are outside the current scope.

**Target release 1.0.0 · Development builds only.** The same Linux 6.18.71 kernel and RAM filesystem have booted in QEMU and on the TA-1168. The phone reported systemd, a read-only `/usr`, the expected storage layout and completed display frames. A separate 6.18.71 lab image also passed physical lid, cover wake and keypad checks. Keep the earlier 6.12.1 build as a control for power and panel comparisons. The installed diagnostic loader still requires a PC. Keep all handset tests in RAM until release. See the [physical boot record](docs/handset-boot.md), [preservation plan](docs/preservation.md) and [release criteria](docs/roadmap.md). Calls, messaging, autonomous boot and integrated Web Apps remain release work.

Read the [comparison with stock KaiOS on the 2720 Flip](docs/kaios-comparison.md) for the design trade-offs, verified handset results and release gaps.

Open [the interactive simulator](simulator/index.html) locally or run `python -m http.server 2720 --bind 127.0.0.1 --directory simulator` and visit [localhost](http://127.0.0.1:2720). See [testing kits](docs/testing-kit.md), [building and testing](docs/development.md), [1.0.0 acceptance criteria](docs/roadmap.md) and the [device checklist](#roadmap).

**Build target** — Buildroot, Linux 6.18 LTS and systemd on 32-bit ARMv7-A. The [2720 board report](https://code.luxferre.top/luxferre/bananarchy) identifies two 1.1 GHz [Cortex-A7 cores](https://www.arm.com/products/silicon-ip-cpu/cortex-a/cortex-a7). Use the ARM hard-float ABI for userspace. The [update design](docs/updates.md) pairs each read-only system image with its kernel and keeps user data separate.

## What using it should feel like

**Developing on the Nokia?** Start with the [RAM-boot quick start](docs/ram-boot.md) for a build, boot and repeat cycle. Try the [first-run preview](simulator/design/index.html?setup) with sample data or see the [Wi-Fi handset trial](docs/wifi-handset-trial.md).

Open the flip to a clock and phone status. Type a number to dial, press OK or the left softkey for **Tools**, or the right softkey for **Camera**. Right on the D-pad opens Contacts. In menus and editors the left softkey goes back. Hold a number key for half a second to type a digit alongside multi-tap letters. Closing the lid blanks the inner screen. A side key briefly wakes the cover clock.

Matrix prints green symbols on black. Each stream has a bright tip that tapers over three characters. Passing tips reveal the time in the rain itself. The upper-left edges of each digit catch more light, and a few letters shift by one pixel as they fade through a more saturated green. The digits return to plain rain for the last quarter of each pass. The colon lingers until the end, with a black gap between the dots. Occasionally two or three letters break away from a digit and fall together.

The inner screen shows the date between Tools and Camera. Closing the lid fills the square cover with just rain and the time for six seconds after the first frame. Either volume key restarts the timer, even while the cover is lit.

One Bit takes its warm LCD background, square outlines and inverted selections from OX62's radio design. Minimal uses quiet monochrome type and a single selection bar. All three share the same controls.

## Proposed split

The [architecture and service map](docs/architecture.md) covers the current handset boot, where each phone function belongs and how calls interrupt web content.

| Runs when | Component | Responsibilities |
| --- | --- | --- |
| From boot | Linux 6.18 LTS, systemd and native services | Radio, calls, SMS, audio, power, storage and networking |
| Whenever the phone is awake | LVGL shell | Home, Tools, Camera, calls, contacts, SMS, settings, alerts and the cover clock |
| When a Web App or Browser opens | On-demand WPE WebKit host | One foreground view with an app identity, keypad navigation and ordinary web permissions |

Start with the **hybrid design**. You should be able to boot, dial, read a message and answer a call without starting WebKit. Native services own phone data and communicate with the shell over D-Bus. The physical call and end keys take priority over web content.

## Web Apps are first-class Tools

**Wikipedia**, **WhatsApp** and **Uber** each have their own entry in Tools. The [offline Wikipedia trial](docs/web-handset-trial.md) confirmed handset scrolling and warm resume. Live network testing is next. [WhatsApp Web](docs/wpe-platform.md#whatsapp-on-the-ta-1168) is the first account test, including linking, keypad chat and session recovery. **Browser** is a separate Tool planned for HTTPS addresses, search and bookmarks. Every flow must work with the physical keypad.

Explore the [interactive interface review](docs/interface-design.md) on the local development server. The preview uses sample data, including for Wi-Fi and messaging.

- **Identity and controls.** The [shared registry](simulator/web-tools.js) defines names, icons, start URLs, allowed origins and keypad actions. In an app, Back dismisses editing, follows that app’s history and then restores the selected Tool. The trial host blocks navigation outside the app’s allowed origins.
- **One active view.** Keep each app’s history and preferences separate. Switch views on demand and retain permitted login state on writable storage. The [memory plan](docs/browser-memory.md) covers calls and memory pressure.
- **Current implementation.** The PC simulator offers an explicit Preview in the desktop browser. On the Nokia, native profiles show an offline state until the WPE host and networking are ready. The engine gets no direct access to phone services.

See [what Bananarchy teaches us](docs/bananarchy.md) about keypad browsing, rendering, radio wake and the two displays.

[OpenFlip's WPE guide](webkit/README.md) describes the shared WebKit 2.54.6+4 source, Snapdragon 205 profile and separate browser SDK. Source verification, JIT execution, WebView rendering and handset compatibility each have their own checks. The phone can boot without starting WebKit.

## First demonstration

On one identified handset, boot Linux 6.18 into a minimal systemd image. Open a Web App, navigate the 240 × 320 page, close the lid and wake the 240 × 240 cover. Stop WebKit and inject a **simulated** incoming call. Open the flip, answer with the green key, end with the red key and verify that the call history survives.

This demonstrates the user interface and failure recovery. Real calls require independent tests of the modem, audio paths, carrier and wake from standby.

## Why start here

| Finding | Design consequence |
| --- | --- |
| [Bananarchy](https://code.luxferre.top/luxferre/bananarchy) reports a working Linux 6.12 port for `nokia-beatles`. The [upstream Linux 6.18 ARM board list](https://github.com/torvalds/linux/blob/v6.18/arch/arm/boot/dts/qcom/Makefile) lacks this phone. | Reuse documented hardware knowledge, review patches individually and build OpenFlip's own userspace. |
| [Igalia's WebKit update, slide 20](https://speakerdeck.com/mariospr/igalia-and-webkit-status-update-and-plans-2026) reports interpreter-only JavaScript and no WebAssembly on ARMv7 in WPE 2.54. | Measure real keypad latency on the Cortex-A7. Keep first-party code small and avoid dependencies that require WebAssembly. |
| The [2720 display work](https://code.luxferre.top/luxferre/bananarchy/commit/b389120328a3b3ee94c0ac89ba6364d0b3f222f3) describes shared panel wiring and backlight. | One component controls presentation. Test the lid transition before polishing either screen. |

## First experiments

1. **Can we recover the handset?** Identify the exact [TA variant](https://www.hmd.com/en_int/support/nokia-2720-user-guide/keys-and-parts), firmware and carrier. Document a route back to stock and verify private backups before any write. The [reference installer](https://code.luxferre.top/luxferre/bananarchy/src/branch/master/MANUAL.md) overwrites user data and clears the stock system by default.
2. **When should WebKit exit?** Compare native Home with WPE stopped, a warm browser after returning Home and a foreground site. Record cold launch, warm return, 95th-percentile key-to-visible-response time, available memory, peak memory across all WPE processes and eight-hour closed-lid drain. Fix signal, brightness, battery and workload. Use stock KaiOS as a baseline for common tasks. Measure usable RAM again after the modem starts.
3. **Can a web app make this a better phone?** Open [WhatsApp Web](https://web.whatsapp.com/) in the ordinary browser with default settings. [WhatsApp describes linking a primary phone](https://faq.whatsapp.com/668538004658079/) and [lists mainstream browsers](https://faq.whatsapp.com/852892549070029/?cms_platform=web&locale=en_US). Test browser acceptance, linking, keypad text entry, sending and receiving, resume and session retention separately. Record what happens with the lid shut and after WPE exits.

**Web compatibility rule** — Users can bookmark any HTTPS site. Recommend a Web App after its normal browser flow works. Use the same browser identity, permissions and navigation tools for every site. No site-specific scripts, unofficial clients or protocol adapters. Record failures against the WPE version and move on. Foreground messaging and background notifications earn separate results. Working WhatsApp chat is a requirement for the owner's daily use. Record incompatibilities before declaring the phone ready.

## Roadmap

The initial versions to evaluate are [Linux 6.18.71](https://www.kernel.org/) and [WPE WebKit 2.54.6](https://wpewebkit.org/release/wpewebkit-2.54.6.html), checked 31 December 2026. Track maintained releases and revisit the kernel before its [projected December 2028 end of support](https://www.kernel.org/category/releases.html).

### 1. Hardware research

- [x] Verify a private recovery copy of both partition tables, boot, recovery, boot metadata and device-specific radio calibration on the TA-1168. See [handset boot](docs/handset-boot.md). Restoration remains untested.
- [ ] Assess [lk2nd](https://github.com/msm8916-mainline/lk2nd) and establish a recovery procedure for that exact handset.
- [ ] Compare the 6.12 board support with [6.18 development work](https://github.com/msm8916-mainline/linux/blob/wip/msm8916/6.18-rc6/arch/arm/boot/dts/qcom/Makefile). Record required drivers, firmware, patch origins and licenses.

### 2. Kernel bring-up

- [ ] Rebuild a pinned 6.18.y ARMv7 kernel and 2720 device tree from a clean environment.
- [x] Boot the RAM image repeatedly through diagnostic lk2nd and receive OpenFlip USB reports from systemd and the LVGL shell.
- [x] Verify USB, the keypad, both panels, lid events, the cover timeout and a volume wake on the TA-1168.
- [x] Match eMMC capacity and all 33 partition labels, indices and boundaries through sysfs on the TA-1168. The [storage tests](docs/handset-boot.md#storage-tests) left the partitions unopened.

### 3. Base OS

- [x] Build a minimal systemd root filesystem with [Buildroot](https://buildroot.org/downloads/manual/manual.html) and boot it on the ARMv7 QEMU profile. Signed rollback is tracked in the [release criteria](docs/roadmap.md).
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

- [ ] Run the [browser switching and call tests](docs/browser-memory.md#handset-tests). Confirm the phone stays responsive and can reclaim the browser's memory.
- [ ] Compare power-on to first usable keypress, lid wake and input latency with the stock baseline.
- [ ] Measure standby drain and reliable wake for calls, texts and alarms across repeated lid cycles.
- [ ] Test inbound and outbound calls, two-way audio, SMS and LTE-only voice on each claimed carrier. Track emergency calling separately through an authorised test facility.

OpenFlip aims to run without Android or KaiOS userspace. Expect to retain parts of the factory boot chain and device firmware. The precise hardware dependencies, redistribution rights and project license are still open. Keep a separate working phone for essential calls during development.
