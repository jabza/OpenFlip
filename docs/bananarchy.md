# What Bananarchy teaches us about the 2720 Flip

[OpenFlip](../README.md) · Research notes, 31 December 2026

[Bananarchy](https://code.luxferre.top/luxferre/bananarchy) reports testing its Linux 6.12 port on the international 2720 Flip, known as `nokia-beatles`. It uses XLibre, a modified dwm window manager and native applications. Its [NeoUI SDK](https://code.luxferre.top/luxferre/bananarchy/src/branch/master/SDK.md) depends on X11. OpenFlip can study the hardware fixes and keypad interactions independently. All device results below are the project's reports. OpenFlip has yet to reproduce them.

## Try a web shortcut before building a browser UI

The [Webarchy manual, section 22](https://code.luxferre.top/luxferre/bananarchy/src/branch/master/MANUAL.md) describes a WebKitGTK browser with focus navigation and a keypad-controlled pointer. Its 2720 profile uses software rendering after unreliable DMA-BUF startup. The same project uses acceleration on other handsets. This is a reason to test both paths on the Flip.

| WPE 2.54.6 path | What the source shows | First check on a 2720 |
| --- | --- | --- |
| [Direct DRM/KMS](https://github.com/WebKit/WebKit/blob/wpewebkit-2.54.6/Source/WebKit/WPEPlatform/wpe/drm/WPEViewDRM.cpp#L204-L213) | The view imports DMA-BUF buffers and rejects other types. | Confirm that the GPU's buffer format and modifier work with the panel's DRM plane. Log failed imports and test repeated opens. |
| [Wayland](https://github.com/WebKit/WebKit/blob/wpewebkit-2.54.6/Source/WebKit/WPEPlatform/wpe/wayland/WPEViewWayland.cpp#L352-L387) | The view accepts DMA-BUF and ARGB8888 shared-memory buffers. | Use a small compositor as the sole display owner. Verify software presentation and switching to the native call screen while WebKit is stalled. |

Changing a rendering setting alone cannot make the direct backend accept shared-memory buffers. Run the same form, scrolling page and sign-in flow on both paths. Record time to first usable input, peak memory for the whole browser, redraws with the lid closed and call interruption. Neither path requires X11.

OpenFlip requires keypad-only focus navigation. A page that requires mouse emulation fails that usability test. Tell every site [the same true thing](web-tool-host.md#what-a-site-learns-about-the-phone) about the phone. Check real sign-in, typing, navigation, reconnection and return from a call.

## Results of the source audit

`make audit` compiles a pinned [Bananarchy board description](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/devices/nokia-beatles/qcom-msm8905-nokia-beatles.dts) for inspection. It reports 22 keypad entries and two lid inputs on GPIOs 92 and 36. All 12 sampled compatible strings occur in the corresponding Linux 6.18.71 sources. The Qualcomm build list lacks a Beatles device tree and the Adreno A3xx catalogue lacks the specific 304.0 ID checked. Keep 6.18 LTS for development. Compare the board-specific changes against the working 6.12 port before selecting the handset kernel. Booting on QEMU cannot validate any of those peripheral drivers.

## Hardware checks to carry into 6.18

| Evidence | OpenFlip test |
| --- | --- |
| [Boot notes](https://code.luxferre.top/luxferre/bananarchy/src/branch/master/MANUAL.md) describe board-specific lk2nd device-tree requirements and use of factory firmware. | Inventory the actual TA variant, preserve recovery and calibration, and review the bootloader and kernel device trees separately. |
| The [cover display fix](https://code.luxferre.top/luxferre/bananarchy/commit/b389120328a3b3ee94c0ac89ba6364d0b3f222f3) documents shared SPI wiring, panel selection and a common backlight. | Test the inner display alone first. Then switch panels repeatedly during scrolling and ringing. Check for flicker, stale private content and transfers to an inactive screen. |
| The [power audit, sections 22–26](https://code.luxferre.top/luxferre/bananarchy/src/branch/master/BATTERY-OPTIMIZATION-ANALYSIS.md) reports a low-power setting that delayed incoming calls on a dual-SIM 2720 until the lid opened. It also identifies microSD and Bluetooth as standby variables. | Start with a conservative idle policy. After each power change, verify that a real incoming call rings with the lid shut, and test SMS and alarms separately. Repeat unplugged with and without a card. |
| The [release notes](https://code.luxferre.top/luxferre/bananarchy/src/branch/master/CHANGELOG.md) record fixes for SIM power rails and TA-1175 headset detection. | Check SIM detection after cold boot and idle. Check microphone, earpiece, loudspeaker and wired headset during a call. Record the carrier and exact variant. |

The first decision is whether the phone can reliably ring and reclaim the screen under load. Compare memory and battery consumption only among configurations that pass that test.
