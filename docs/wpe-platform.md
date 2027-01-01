# WPE WebKit on the Nokia 2720 Flip

**First objective** — Render one offline form at 240 × 320 in an ARMv7 WPE WebView, operate it entirely by keypad, then interrupt it with a native call screen. Keep the existing [QEMU smoke test](development.md) working without a browser.

## What is available

| Evidence | What it establishes |
| --- | --- |
| OpenFlip's resolved Buildroot 2026.11 configuration | 32-bit Cortex-A7, hard-float glibc, C++, shared libraries, NPTL and `BR2_PACKAGE_WPEWEBKIT_ARCH_SUPPORTS=y`. The guest has no selected WPE, GLES/EGL provider or Wayland stack. LVGL draws in RAM. The desktop simulator opens confirmed URLs in the host browser. |
| [Buildroot package](https://github.com/buildroot/buildroot/tree/2026.11/package/wpewebkit) | The local recipe pins **2.50.5**. It selects WPEBackend-fdo, libwpe indirectly, Wayland and protocols, and needs EGL and GLES. It disables MiniBrowser. Enabling this package alone would leave us without the requested engine revision or a browser UI. |
| [OX62 ARMv7 work](https://github.com/jabza/OX62/tree/55a19af7afc797eb4e6e2ee10203744fcbaf871a/webkit-2.54-armv7) | The 43 engine patches and nine selected browser patches apply to WPE 2.54.6 with two OpenFlip build fixes. The [engine comparisons](ox62-feedback.md) pass under ARM QEMU. |
| Full WPE configuration | The headless and Wayland backends, JIT, Wasm and sandbox passed option checks with a temporary ARM development sysroot. Link, rendering, sandbox startup and packaged handset operation need their own tests. |

## First-class Web Apps

The [registry](../simulator/web-tools.js) gives each Tool a stable identity, icon, permitted origins and keypad actions. The shell keeps its selected row through interruptions. Wikipedia has its own search and launch flow. Browser retains a distinct identity for general navigation. On the simulator, **Preview** explicitly opens a Web App destination in the desktop browser. Native offline panels show that web access is unavailable. The eventual WPE host handles one active view, restricts navigation by the Tool’s policy and keeps phone controls outside the content process.

## Build a separate browser profile

Keep the small smoke image as a control. Add a distinct Buildroot external package for the pinned WebKit source and reviewed patch series, with source hashes, original attribution and licence files. Avoid installing both engines in the same sysroot. Patch 0016 concerns the standalone JSC test build. Track the drawing patches separately.

1. **Reproduce the JSC tests.** OX62 uses [Clang 18, LLD, Thumb-2, NEON VFPv4 and hard float](https://github.com/jabza/OX62/blob/55a19af7afc797eb4e6e2ee10203744fcbaf871a/webkit-2.54-armv7/test/toolchain.cmake). OpenFlip uses GCC 16 with Thumb-2, NEON VFPv4 and hard float for this standalone engine. See the [hardware measurements](handset-tests.md). Keep the hard-float ABI and use the Buildroot target sysroot for the integrated build. Run the compiler checks and numeric WebAssembly tests again on the exact revision. Record unsupported features such as Wasm SIMD and JSPI separately.
2. **Configure the full port.** Start with `PORT=WPE`, `ENABLE_WPE_PLATFORM=ON`, `ENABLE_WPE_1_1_API=OFF` and `ENABLE_WPE_LEGACY_API=OFF` for the WPE 2.0 API. Enable headless and Wayland. Initially disable the direct DRM backend. Verify the resolved features and installed libraries against [the exact source options](https://github.com/WebKit/WebKit/blob/5bc83b47b348071004f7a448ad3b07b684ffebe4/Source/cmake/OptionsWPE.cmake). Confirm JIT and Wasm in an actual WebView as well as in the shell.
3. **Stage dependencies.** Budget host CMake, Ninja, Python, Ruby, gperf and unifdef. Target libraries include GLib/GIO, libsoup 3 with a TLS backend and trusted roots, ICU, HarfBuzz, FreeType, Fontconfig and fonts, xkbcommon, Epoxy, libgcrypt, libtasn1, libxml2, SQLite, zlib, JPEG, PNG and WebP. Check optional codecs and XSLT against the resolved build. Start without media streaming, WebRTC or WebDriver. Verify bubblewrap, libseccomp and xdg-dbus-proxy with the sandbox enabled before loading network content. Measure the installed size before setting a filesystem budget.

## Display and input

For simulation, test headless startup first. Then try the [Wayland view](https://github.com/WebKit/WebKit/blob/5bc83b47b348071004f7a448ad3b07b684ffebe4/Source/WebKit/WPEPlatform/wpe/wayland/WPEViewWayland.cpp#L350-L390) with a small compositor and ARGB8888 shared buffers. The pinned port requires Wayland 1.20 and protocols 1.24 or newer for that backend. The [deferred OpenGL patch](../webkit/ox62/browser/0006-WPE-start-OpenGL-only-when-the-settings-want-it.patch) is in the active series. Test startup without a render node before claiming software support.

On the phone, keep one display owner responsible for both panels and call pre-emption. The [direct DRM backend](https://github.com/WebKit/WebKit/blob/5bc83b47b348071004f7a448ad3b07b684ffebe4/Source/WebKit/WPEPlatform/wpe/drm/WPEViewDRM.cpp#L204-L213) takes DMA-BUF only. It needs GBM, libdrm, libinput and udev. Evaluate it separately after validating Mesa/Freedreno, supported formats and modifiers, panel handoff and recovery from a stalled browser. Leave the Mali-specific kernel patch out of the Qualcomm port. See [Bananarchy's display findings](bananarchy.md).

One full-screen ARGB8888 surface is 307,200 bytes at 240 × 320. The native RGB565 surface is 153,600 bytes. These figures exclude engine processes, decoded assets, caches and GPU allocations. Reuse buffers only after release, bound the queue and stop presenting web frames on lid close. Follow the [whole-service memory tests](browser-memory.md) with real calls and the modem online.

Browser and Web Apps share one on-demand host with one active view. The shell retains the physical call, end and lid controls. Test D-pad focus and scrolling, OK activation, keypad text entry, Back through history and return to the previous Tools selection. A pointer-only action fails the compatibility test. Check visible focus and preserved input through interruption, then repeat with a hung and a terminated web process.
