# OpenFlip

OpenFlip is an internal project to replace KaiOS on the **2019 international Nokia 2720 Flip** with an independent Linux system built from open-source components. The phone should be usable with one hand, answer calls when the browser fails, and spend most of its time asleep with the lid closed.

Keep ARMv7 WPE WebKit patches with OpenFlip's Buildroot configuration. Evaluate JavaScript JIT and WebAssembly support on this handset. Public releases, a standalone WebKit project and support for other devices are outside the current scope.

**Target release 1.0.0 · Development builds only.** The TA-1168 boots a five-minute OpenFlip session from RAM via the installed diagnostic lk2nd. The phone runs the pinned 6.12.1-msm8916 board kernel, Buildroot userspace, systemd and LVGL. QEMU virt runs Linux 6.18 LTS. See the [physical boot record](docs/handset-boot.md) and earlier [stock-kernel tests](docs/handset-tests.md). The RAM image is temporary and must stay out of storage partitions. Calls, messaging, normal boot and integrated web browsing remain release work.

Open [the interactive simulator](simulator/index.html) locally or run `python -m http.server 2720 --bind 127.0.0.1 --directory simulator` and visit [localhost](http://127.0.0.1:2720). See [testing kits](docs/testing-kit.md), [building and testing](docs/development.md), [1.0.0 acceptance criteria](docs/roadmap.md) and the [device checklist](#roadmap).

**Build target** — Buildroot, Linux 6.18 LTS and systemd on 32-bit ARMv7-A. The [2720 board report](https://code.luxferre.top/luxferre/bananarchy) identifies two 1.1 GHz [Cortex-A7 cores](https://www.arm.com/products/silicon-ip-cpu/cortex-a/cortex-a7). Use the ARM hard-float ABI for userspace. The [update design](docs/updates.md) pairs each read-only system image with its kernel and keeps user data separate.

## What using it should feel like

Open the flip to a clock and phone status. Type a number to dial, press OK or the left softkey for **Tools**, or the right softkey for **Camera**. Right on the D-pad opens Contacts. Back restores the previous selection. Closing the lid blanks the inner screen. A side key briefly wakes the cover clock.

Matrix prints green symbols on black. Each stream has a bright tip that tapers over three characters. Passing tips reveal the time in the rain itself. The upper-left edges of each digit catch more light, and a few letters shift by one pixel as they fade through a more saturated green. The digits return to plain rain for the last quarter of each pass. The colon lingers until the end, with a black gap between the dots. Occasionally two or three letters break away from a digit and fall together.

The inner screen shows the date between Tools and Camera. Closing the lid fills the square cover with just rain and the time for eight seconds. Either volume key wakes it again.

One Bit takes its warm LCD background, square outlines and inverted selections from OX62's radio design. Minimal uses quiet monochrome type and a single selection bar. All three share the same controls.

## Proposed split

| Runs when | Component | Responsibilities |
| --- | --- | --- |
| From boot | Linux 6.18 LTS, systemd and native services | Radio, calls, SMS, audio, power, storage and networking |
| Whenever the phone is awake | LVGL shell | Home, Tools, Camera, calls, contacts, SMS, settings, alerts and the cover clock |
| When a web shortcut or the browser opens | On-demand WPE WebKit host | One full-screen website at a time, with normal browser permissions |

Start with the **hybrid design**. You should be able to boot, dial, read a message and answer a call without starting WebKit. Native services own phone data and communicate with the shell over D-Bus. The physical call and end keys take priority over web content.

## Web apps are websites

The planned **Browser** tool supports arbitrary HTTPS addresses, search, bookmarks and **Add to Tools**. A named website appears alongside native utilities. Selecting it loads the live site at the top level in a full-screen [WPE WebView](https://wpewebkit.org/blog/2026-10-06-wpe-platform.html). The site supplies its own code. The current simulator previews destinations and hands confirmed links to the host browser. WPE integration is pending.

- **One active view.** Reuse one on-demand browser host. Give each newly opened shortcut its own page history. The [browser memory plan](docs/browser-memory.md) covers switching, saved logins and call interruptions.
- **One set of controls.** D-pad moves focus between real controls or scrolls. OK activates. Back closes an editor, follows history, then restores the selection in Tools. Keep zoom, site address and permissions available from a softkey. Show the destination domain when a link leaves the site, especially during sign-in. Never emulate a mouse. A site profile may set zoom, layout and shortcuts to ordinary public URLs.
- **One default profile.** Web shortcuts share the ordinary browser profile and its origin rules. They get no privileged phone API. Keep any future privileged local tools separate from the browser.

See [what Bananarchy teaches us](docs/bananarchy.md) about keypad browsing, rendering, radio wake and the two displays.

[OpenFlip's WPE experiment](webkit/README.md) pins 2.54.6 and the 34-patch OX62 ARMv7 engine series. We check the release source, JavaScriptCore compilation, actual JIT execution, WPE rendering and handset behaviour separately. None of these require starting a browser at boot.

## First demonstration

On one identified handset, boot Linux 6.18 into a minimal systemd image. Open a web shortcut, navigate the 240 × 320 page, close the lid and wake the 240 × 240 cover. Stop WebKit and inject a **simulated** incoming call. Open the flip, answer with the green key, end with the red key and verify that the call history survives.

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

**Web compatibility rule** — Users can bookmark any HTTPS site. Recommend a shortcut only after its normal browser flow works. Use the same browser identity, permissions and navigation tools for every site. No site-specific scripts, unofficial clients or protocol adapters. Record failures against the WPE version and move on. Foreground messaging and background notifications earn separate results. WhatsApp compatibility does not gate the OS release.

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

- [ ] Launch an HTTPS shortcut in sandboxed ARMv7 WPE, submit a form by keypad and reopen it after a browser restart.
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
