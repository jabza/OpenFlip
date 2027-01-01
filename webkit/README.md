# OpenFlip WPE for ARMv7

The browser is an opt-in experiment. Use the separate [WPE platform notes](../docs/wpe-platform.md) and [memory plan](../docs/browser-memory.md) for rendering and lifecycle decisions. The boot image stays independent.

## Exact source

| Input | Scope |
| --- | --- |
| [WPE WebKit 2.54.6](https://wpewebkit.org/releases/wpewebkit-2.54.6.tar.xz.sums) | Release archive pinned by SHA-256 in [prepare-wpe.py](../scripts/prepare-wpe.py). |
| [OX62 3b4d007](https://github.com/jabza/OX62/tree/3b4d007a1bf6581cf9e73df77cc028ddcd6c09ac/webkit-2.54-armv7) | 34 ARM engine patches preserving authorship. Only Source changes are applied. The release tarball omits upstream JSTests and developer harness files. |
| OX62 drawing 0001, numbered 0032 locally | Allow WPE to defer OpenGL initialization when acceleration is disabled. The Allwinner/Mali DRM scheduler patch is excluded. |
| OpenFlip 0001 | Skip the JSCOnly diagnostic disassembler when the WPE archive omits Capstone. Retain the OX62 build guard against falling back to the C interpreter. |
| [OpenFlip 0002](openflip/0002-armv7-include-jsset.patch) | Include JSSet.h directly in the 32-bit DFG implementation. GCC 16 needs the complete type for the call introduced by OX62 0032. |

Patches 0032–0034 cover Map and Set iteration, the empty value representation in metadata and the array length inline cache. The [engine fixture](../tests/web/engine.js) warms up empty collections before adding entries and checks that truncated arrays keep holes. See the [TA-1168 measurements](../docs/handset-tests.md).

Keep the regular expression JIT off. OX62 reports two incorrect matches with seed 105. The five browser changes marked `not-built-yet` stay outside this series. Test scrolling and CSS separately with WebCore. The pressure patch delays memory relief, which needs call-interruption tests on 512 MB. The two media changes depend on features disabled in the lean build.

The [series manifest](series.sha256) controls patch order and content. Changes require an explicit source review. The OX62 patch licences follow the original WebKit files (BSD and LGPL 2.1 or later). The patch set targets the Cortex-A7 instruction set. OX62 has four cores, Mali-400 and 1 GB RAM. OpenFlip has two cores, Adreno 304 and 512 MB RAM. Neither timing nor memory figures transfer between the devices.

## Reproduce the engine experiment

From the [Linux development environment](../docs/development.md) with Python 3.12+, Git, Ruby with JSON and YAML, Ninja, gperf, CMake, Perl and qemu-arm available, run

```sh
bash scripts/dev.sh web-source
WEB_JOBS=3 bash scripts/dev.sh jsc-test
```

The first command verifies the archive and patch contents, applies the series to a clean source tree and records changed paths in `$WORK/webkit-src/openflip-source.json`. Repeating it independently reconstructs the patched files in a temporary directory and checks the cached tree. Set WORK to an empty Linux directory to start afresh. The default is `~/.cache/openflip`.

The second command uses the Buildroot toolchain and stages ARM ICU without adding a browser to the phone image. It builds the stand-alone JavaScriptCore shell in `out/jsc-arm` (override JSC_OUT for fast native Linux storage). It targets hard-float Thumb-2, Cortex-A7 and NEON/VFPv4. The ARM section of `Source/WTF/wtf/PlatformEnable.h` restores BBQ after generic CMake feature dependencies disable it. The C++ build guard and a runtime check are both needed.

Use `node tests/web/engine.js` as a host sanity check. An ARM pass requires the same fixture under qemu-arm with evidence of Baseline, DFG and WebAssembly BBQ compilation. Check `openflip-engine.log` for those tiers. Working WebAssembly alone does not identify the compiler. Neither a Node pass nor a JSCOnly pass proves browser rendering. The offline [keypad form](../tests/web/index.html) is the next WPE test.

## First browser profile

The [lean preset](lean.cmake) targets a headless test and a Wayland shared-memory presentation path. It explicitly keeps bubblewrap sandboxing, JavaScript JIT and WebAssembly. It omits legacy libwpe, Cog, developer interfaces, WebGL, WebGPU, gamepad, speech, spellcheck and multimedia for the first measurement. Expect missing video, WebRTC, and audio features in that profile. Reintroduce individual features only with a measured cost and a working site test. Keep the original executable and debug information on the build host when stripping a copy for a device.

The minimal guest SDK does not contain the full WPE dependency stack. Once a separate WPE-capable ARM SDK is available, use `WPE_TOOLCHAIN=/absolute/path/toolchainfile.cmake bash scripts/dev.sh wpe`. This is an integration target, not a tested browser build. Keep the host and all helpers in a single systemd service cgroup. Measure total resident memory and call latency with the modem online before deciding runtime limits. User-mode QEMU has the host's memory budget and cannot answer the 512 MB question.
