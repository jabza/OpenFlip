# WPE WebKit on the Nokia 2720 Flip

**First objective** — Render one offline form at 240 × 320 in an ARMv7 WPE WebView, operate it entirely by keypad, then interrupt it with a native call screen. Keep the existing [QEMU smoke test](development.md) working without a browser.

## What is available

| Evidence | What it establishes |
| --- | --- |
| OpenFlip's resolved Buildroot 2026.11 configuration | 32-bit Cortex-A7, hard-float glibc, C++, shared libraries, NPTL and `BR2_PACKAGE_WPEWEBKIT_ARCH_SUPPORTS=y`. The guest has no selected WPE, GLES/EGL provider or Wayland stack. LVGL draws in RAM. The desktop simulator opens confirmed URLs in the host browser. |
| [Buildroot package](https://github.com/buildroot/buildroot/tree/2026.11/package/wpewebkit) | The local recipe pins **2.50.5**. It selects WPEBackend-fdo, libwpe indirectly, Wayland and protocols, and needs EGL and GLES. It disables MiniBrowser. Enabling this package alone would leave us without the requested engine revision or a browser UI. |
| [Shared ARM32 WebKit](../webkit/README.md) | OpenFlip pins a private Git commit based on WebKit 2.54.6+4. The shared tree carries the Snapdragon 205 profile, compiler changes and test scripts. The [earlier OX62 comparisons](ox62-feedback.md) and [stock handset results](handset-tests.md) cover previous builds. |
| Browser build | A separate Buildroot SDK supplies ARM dependencies. Check the generated WPE options, linked libraries, sandbox, painting and keypad behaviour independently. The native image does not require any of them. |

## First-class Web Apps

The [registry](../simulator/web-tools.js) defines a distinct ID, icon, allowed origins and keypad actions for WhatsApp, Wikipedia and Uber. WhatsApp opens the web chat destination, Wikipedia has a search action and Uber targets its mobile site. All three still need validation on the ARM runtime. Browser is a separate Tool for general navigation.

The PC simulator's **Preview** opens a destination in the desktop browser. The ordinary native image shows an offline panel. In the opt-in trial, the shell sends a registered ID to the [WPE host](../native/web/tool-host.c). The host accepts one active view, restricts navigation by origin and rejects arbitrary URLs. The shell owns the panels, keypad and interruption handling.

## Wikipedia on the TA-1168

Use [Wikipedia first](web-handset-trial.md) to check rendering, keypad navigation and return to Tools without an account. The isolated `--wikipedia` test checks the portal only. Use the actual tool for searches and link navigation.

## WhatsApp on the TA-1168

The first account test is [WhatsApp Web](https://web.whatsapp.com/). The local simulator and native shell both use the `whatsapp` manifest ID. The allowed top-level origin is `https://web.whatsapp.com`. This is a navigation boundary. An embedded site may also need resources from other hosts. Preserve normal WebKit user-agent, TLS, storage, permission and sandbox behaviour.

1. Follow the [ARM32 build guide](../webkit/README.md#first-browser-profile) to prepare `wpe-runtime-base`, configure and build the port in a revision-specific directory with prefix `/usr`. Check the [kernel](web-kernel.md) and [runtime](web-runtime.md). Confirm sandboxed offline HTML, keypad input and the local form test on ARM.
2. Compile the fixed-target [site probe](../native/web/site-probe.c) using `python3 -B scripts/site-probe.py --sdk "$WORK/wpe-sdk"`. This checks compilation only. Add `--link` with a fresh output path once WPE is built. Start the linked probe without arguments for an offline check. The [isolated network fixture](web-net-test.md) checks TLS separately without contacting the site. Only `--whatsapp` requests the site. For that test, run the probe unprivileged inside a disposable ARM environment with a working network, verified time and trust store. Keep diagnostic output limited to status codes. No account material in captures, logs or fixtures.
3. A `loaded` result can be a login page. The probe uses an ephemeral session and cannot validate linking or persistence. On the interactive phone, let the owner link through the ordinary website, select a chat, scroll, compose by keypad and confirm a send themselves. Verify receipt and return to the same conversation. Confirm a call pre-empts the site, Back restores Tools and closing the lid stops drawing.
4. Reopen the site using the same protected browser profile after host exit and after a reboot. Check sign-out and session invalidation. Keep foreground messaging and background notifications as distinct results. If the default browser is rejected or keypad navigation fails, record the failure. Never present a successful HTML load as working chat.

## Build a separate browser profile

Keep the small smoke image as a control. Use a separate Buildroot output for the SDK and a disposable root for testing the installed WPE libraries. Keep the licence files and attribution with the matching source revision.

1. **Check JavaScriptCore.** Run `bash scripts/dev.sh jsc-compare` against the [pinned commit](../webkit/revision). It uses the phone's hard-float Buildroot toolchain, the shared Cortex-A7 preset and [digest-checked comparison fixtures](../tests/web/compare-arm32.py). Check Baseline, DFG and BBQ compilation independently of browser operation.
2. **Configure the full port.** The shared `arm32/profiles/msm8905.cmake` and [product preset](../webkit/lean.cmake) select the WPE 2.0 API, headless and Wayland backends, sandbox and software rendering path. Inspect the [resolved features](../scripts/check-wpe-profile.cmake). Confirm JIT and Wasm in an actual WebView as well as in the shell.
3. **Stage dependencies.** Budget host CMake, Ninja, Python, Ruby, gperf and unifdef. Target libraries include GLib/GIO, libsoup 3 with a TLS backend and trusted roots, ICU, HarfBuzz, FreeType, Fontconfig and fonts, xkbcommon, Epoxy, libgcrypt, libtasn1, libxml2, SQLite, zlib, JPEG, PNG and WebP. Check optional codecs and XSLT against the resolved build. Start without media streaming, WebRTC or WebDriver. Verify bubblewrap, libseccomp and xdg-dbus-proxy with the sandbox enabled before loading network content. Measure the installed size before setting a filesystem budget.

## Display and input

For simulation, test headless startup first. Then try the [Wayland view](https://github.com/WebKit/WebKit/blob/5bc83b47b348071004f7a448ad3b07b684ffebe4/Source/WebKit/WPEPlatform/wpe/wayland/WPEViewWayland.cpp#L350-L390) with a small compositor and ARGB8888 shared buffers. The pinned port requires Wayland 1.20 and protocols 1.24 or newer for that backend. Test startup and actual painting without a render node before claiming software support.

On the phone, keep one display owner responsible for both panels and call pre-emption. The [direct DRM backend](https://github.com/WebKit/WebKit/blob/5bc83b47b348071004f7a448ad3b07b684ffebe4/Source/WebKit/WPEPlatform/wpe/drm/WPEViewDRM.cpp#L204-L213) takes DMA-BUF only. It needs GBM, libdrm, libinput and udev. Evaluate it separately after validating Mesa/Freedreno, supported formats and modifiers, panel handoff and recovery from a stalled browser. Leave the Mali-specific kernel patch out of the Qualcomm port. See [Bananarchy's display findings](bananarchy.md).

One full-screen ARGB8888 surface is 307,200 bytes at 240 × 320. The native RGB565 surface is 153,600 bytes. These figures exclude engine processes, decoded assets, caches and GPU allocations. Reuse buffers only after release, bound the queue and stop presenting web frames on lid close. Follow the [whole-service memory tests](browser-memory.md) with real calls and the modem online.

Test each Web App with one on-demand host and one active view. General Browser navigation needs its own entry point. The shell retains the physical call, end and lid controls. Test D-pad focus and scrolling, OK activation, keypad text entry, Back through history and return to the previous Tools selection. A pointer-only action fails the compatibility test. Check visible focus and preserved input through interruption, then repeat with a hung and a terminated web process.
