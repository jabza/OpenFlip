# OX62 ARMv7 compatibility report

These results concern historical builds from the OX62 patch series. OpenFlip now consumes a [pinned shared ARM32 tree](../webkit/README.md#exact-source). The [current comparison runner](../tests/web/compare-arm32.py) reads verified fixtures from that checkout. Record new results against the exact Git revision.

## 55a19af comparison on ARMv7

The [OX62 import](https://github.com/jabza/OX62/tree/55a19af7afc797eb4e6e2ee10203744fcbaf871a/webkit-2.54-armv7) used all 43 engine patches. With the same GCC 16 toolchain the original 34-patch control appeared correct with regex JIT enabled, but the interpreter disagreed with Node on seed 105, case 159. Disabling the JIT alone did not resolve it.

On the 43-patch build the original comparison runner produced identical results to Node for all 1,500 seed-105 cases in both modes and 300 generated Wasm programs. The ARM compiler trace also showed Baseline, DFG and BBQ execution. The tests ran under qemu-arm. Rerun on the handset before carrying over any performance numbers. The GCC fix below is now in the shared tree.

## Patch 0032 depends on an indirect include

[OX62 revision 3b4d007](https://github.com/jabza/OX62/tree/3b4d007a1bf6581cf9e73df77cc028ddcd6c09ac/webkit-2.54-armv7) applied to the WPE WebKit 2.54.6 release archive. OpenFlip used the JSCOnly port with GCC 16.2.0, Cortex-A7 Thumb-2, NEON VFPv4 and hard float. The failing configuration had WebAssembly, Baseline and DFG enabled, FTL disabled and no Capstone in the source archive.

```text
Source/JavaScriptCore/dfg/DFGSpeculativeJIT32_64.cpp:5780:40:
error: incomplete type ‘JSC::JSSet’ used in nested name specifier
```

The `compileMapStorage` implementation calls `JSSet::offsetOfStorage()`. OpenFlip originally added an explicit `JSSet.h` include after `JSPropertyNameEnumerator.h`, as in the 64-bit implementation. Shared ARM32 commit `962acc24` carries that include directly.

The original failure occurred on the release archive with GCC. OX62's own Clang and Git build may supply the header transitively. This is a build portability issue. The fixed build compiled, linked and ran the [ARM regression fixture](../tests/web/engine.js) under Cortex-A7 QEMU. The fixture warms up empty maps and sets, populates them, checks iteration order and callback counts, and checks array holes after shrinking and expanding the length.

The same test passed on an actual dual-core Nokia TA-1168 with 512 MB RAM. Compiler logs confirmed DFG compilation of `iterated`, `visited` and `truncate`. The pinned OX62 `test/wasmops.js` also passed on the 34-patch build with zero incorrect results and zero changed operands in 70.466 seconds. See the [run details](handset-tests.md#updated-34-patch-build).

## Local test harness observations

* Separate compilation traces from fixture output when parsing pass markers. The asynchronous compiler can write in the middle of a line. The stock-phone tier checks use synchronous compilation, while timing tests retain the normal scheduler.
* The OX62 numeric Wasm test on a TA-1168 took just over 62 seconds on the initial build. A 60-second test limit interrupted a valid run. Allow longer on real hardware.
* The 32-bit shell could open the script on WSL's Linux filesystem after failing to open the same file on a Windows mount. The test runner copies the fixture to Linux storage first.
* A stripped ARM kit needs the transitive dependency `libatomic.so.1` with this Buildroot toolchain.

The [shared MSM8905 profile](../webkit/README.md#first-browser-profile) enables the regex JIT. The standalone tests do not exercise WebCore, the browser process model or rendering.
