# Nokia 2720 Flip hardware tests

These tests run our ARM binaries as temporary processes under KaiOS. They do not flash a partition, install an application, change the lock state, collect keystrokes or replace the running UI. The [boot diagnostic](handset-boot.md) is a separate experiment.

## Identified device

| Stock measurement | Observed |
| --- | --- |
| Product | Nokia 2720 Flip, TA-1168, firmware 22.01.17.02 |
| CPU | SoC ID 331 (0x14b), two ARMv7 cores, CPU part 0xc07, Thumb-2, NEON, VFPv4 |
| Kernel | 3.10.49, armv7l |
| Memory | 409,248 KiB visible under the stock kernel. 262,140 KiB swap reported. Measure again with the OpenFlip kernel. |
| Screen modes | fb0 240 × 320, fb1 240 × 240, both 16 bpp |
| Input devices | Matrix keypad, Hall sensor, power key and GPIO keys enumerated |
| eMMC user area | 7,634,944 sectors of 512 bytes. Boot 25,552 KiB, recovery 25,600 KiB, system 819,200 KiB, cache 204,800 KiB, userdata 2,506,735 KiB. |

The [partition map](../board/nokia-beatles/ta-1168-22.01.17.02.csv) records name, index, start and length from stock sysfs and the boot device symlinks. It contains no partition data or unique IDs. Check it against a verified GPT read before relying on it for recovery.

## Reproduce the hardware run

The measurements below describe earlier OX62 builds. To run the same types of checks on the [current shared ARM32 source](../webkit/README.md#exact-source), build the local kit in the [Linux development environment](development.md). Choose the renderer alone or the renderer plus JavaScriptCore. The latter strips copies of the ARM libraries and checks the payload under QEMU.

```sh
bash scripts/dev.sh stock-kit
# Alternatively, include JavaScriptCore
bash scripts/dev.sh stock-kit-jsc
```

The JSC kit stages the revision, `msm8905.env` and selected `arm32/test` fixtures in the ignored `out/nokia-beatles/stock-test` directory. Keep these private files local. On the PC, check the staged revision and allowed settings without contacting a phone.

```powershell
python scripts/test-stock.py --print-jsc-profile
```

For an actual hardware run, use only a matching Nokia running stock KaiOS, with authorised USB debugging and no other attached ADB devices. Pass `--adb PATH` if platform-tools is outside PATH and the local SDK directory. Choose the matching test from the repository root.

```powershell
python scripts/test-stock.py
python scripts/test-stock.py --jsc
```

The optional `--wasmops` and `--arm32-bench` checks use the staged `wasmops.js` and `bench.js` files by default. The runner verifies their SHA-256 digests before ADB access. `--benchmark` runs the separate OpenFlip allocation comparison.

The launcher requires the recorded product, firmware, TA and SoC, and pins the USB transport for the duration. Allow about 60 MiB of temporary storage with JSC enabled. It places only the named files in a private random directory under `/data/local/tmp` and cleans up on exit. Keep the cable attached until `OPENFLIP_STOCK_CLEAN`. A lost connection can leave that directory on the phone. Logs in `out/nokia-beatles/` contain only test results and counters.

## Interpreting the results

The following results predate the current [shared source pin](../webkit/revision). No handset results for that revision are recorded here.

* LVGL 9.4.0 produced 14 matching frame checksums on the Nokia and QEMU. This covers both splash sizes, themes, a simulated call and navigation. The first timed run took 102 ms for the whole script, with peak RSS of 628 KiB. Physical display scanout, input handling, power and radio operation need their own tests.
* The JavaScriptCore check forces synchronous compilation for reproducible tier evidence. It requires Baseline, DFG, BBQ and the expected JS and Wasm results. The initial 31-patch build used 13,840 KiB peak RSS for the short fixture. There is no DOM, WebView, page compositor, networking process or real website in this figure.
* The [allocation benchmark](../tests/web/handset.js) uses normal asynchronous compilation. It parses 96 generations of 1,024 synthetic items, indexes and sorts them, formats eight visible rows and retains four generations. All runs must return 993519680. Each setting runs four times in balanced order, in fresh processes. The [measurement helper](../native/probe/measure.c) uses the monotonic clock and wait4 peak RSS. Timing includes loading the process and excludes USB transfer.

### Initial profile selection

The first round used the 31-patch engine. Each row gives the median of four trials on the same handset. A second round included 6 and 4 MiB, which traded a small further reduction for longer median runtimes.

| Large-heap setting | Median peak RSS (KiB) | Median time (ms) |
| --- | ---: | ---: |
| 32 MiB default | 43,100 | 1,287.5 |
| 16 MiB | 35,950 | 1,316 |
| 8 MiB | 27,572 | 1,256.5 |
| 8 MiB with one compilation worker | 27,574 | 1,273 |

The [shared MSM8905 profile](../webkit/README.md#first-browser-profile) retains the 8 MiB minimum heap target selected in these tests and leaves compiler scheduling unchanged. The collector can grow the heap as live data increases. Use these variables only for the web runtime. Remeasure the full process group, page responsiveness and native call latency before setting any production memory limit.

### Updated 34-patch build

The [OX62 3b4d007](https://github.com/jabza/OX62/tree/3b4d007a1bf6581cf9e73df77cc028ddcd6c09ac/webkit-2.54-armv7) port includes the [explicit JSSet header](ox62-feedback.md). The stripped JavaScriptCore library tested on this phone had SHA-256 `2921c02bb991d4a8a3e56beaec4cb1f8798ed65db744f9ebbbf784aa28d4e8a6`. The expanded fixture now checks maps, sets and truncated arrays. It logged 10 Baseline compilations, 15 DFG compilations including all three new test functions, and four BBQ functions. Peak RSS was 30,432 KiB for that expanded test. Its workload differs from the shorter 31-patch smoke run.

| Large-heap setting | Median peak RSS (KiB) | Median time (ms) |
| --- | ---: | ---: |
| 32 MiB default | 43,040 | 1,296.5 |
| **8 MiB selected** | **27,508** | **1,273.5** |
| 6 MiB | 26,484 | 1,302.5 |
| 4 MiB | 25,656 | 1,324.5 |

The 8 MiB setting saved 15,532 KiB (36.1%) in the list test. It had the lowest observed median time, though individual times overlap. The smaller targets saved up to 1,852 KiB more, with longer medians. Repeat these comparisons with a real page before assuming the same savings for WPE.

The 34-patch build completed the pinned OX62 numeric Wasm fixture in 70,466 ms with a peak RSS of 74,236 KiB. It reported zero wrong results and zero operands changed. This fixture compiles many modules and exercises traps and unaligned accesses. It does not test all WebAssembly features, browser integration, audio or graphics.
