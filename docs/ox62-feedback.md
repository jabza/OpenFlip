# OX62 ARMv7 compatibility report

## Patch 0032 depends on an indirect include

[OX62 revision 3b4d007](https://github.com/jabza/OX62/tree/3b4d007a1bf6581cf9e73df77cc028ddcd6c09ac/webkit-2.54-armv7) applied to the WPE WebKit 2.54.6 release archive. OpenFlip uses the JSCOnly port with GCC 16.2.0, Cortex-A7 Thumb-2, NEON VFPv4 and hard float. The failing configuration has WebAssembly, Baseline and DFG enabled, FTL disabled and no Capstone in the source archive.

```text
Source/JavaScriptCore/dfg/DFGSpeculativeJIT32_64.cpp:5780:40:
error: incomplete type ‘JSC::JSSet’ used in nested name specifier
```

The new `compileMapStorage` calls `JSSet::offsetOfStorage()`. Include `JSSet.h` explicitly after `JSPropertyNameEnumerator.h`, just as the 64-bit implementation includes the full type. The [one-line patch](../webkit/openflip/0002-armv7-include-jsset.patch) preserves the upstream series unchanged.

The original failure occurred on the release archive with GCC. OX62's own Clang and Git build may supply the header transitively. This is a build portability issue. The fixed build compiled, linked and ran the [ARM regression fixture](../tests/web/engine.js) under Cortex-A7 QEMU. The fixture warms up empty maps and sets, populates them, checks iteration order and callback counts, and checks array holes after shrinking and expanding the length.

The same test passed on an actual dual-core Nokia TA-1168 with 512 MB RAM. Compiler logs confirmed DFG compilation of `iterated`, `visited` and `truncate`. The pinned OX62 `test/wasmops.js` also passed on the 34-patch build with zero incorrect results and zero changed operands in 70.466 seconds. See the [run details](handset-tests.md#updated-34-patch-build).

## Local test harness observations

* Separate compilation traces from fixture output when parsing pass markers. The asynchronous compiler can write in the middle of a line. The stock-phone tier checks use synchronous compilation, while timing tests retain the normal scheduler.
* The OX62 numeric Wasm test on a TA-1168 took just over 62 seconds on the initial build. A 60-second test limit interrupted a valid run. Allow longer on real hardware.
* The 32-bit shell could open the script on WSL's Linux filesystem after failing to open the same file on a Windows mount. The test runner copies the fixture to Linux storage first.
* A stripped ARM kit needs the transitive dependency `libatomic.so.1` with this Buildroot toolchain.

OpenFlip keeps the regular expression JIT off per the upstream report. The five browser experiments have not been validated by these standalone JavaScriptCore tests.
