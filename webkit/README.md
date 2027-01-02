# OpenFlip WPE for ARMv7

OpenFlip builds the web runtime separately from its native phone image. Wikipedia, Maps and Uber are standalone Web Apps awaiting validation. Browser is a separate Tool for general navigation. See the [platform plan](../docs/wpe-platform.md) and [memory policy](../docs/browser-memory.md).

## Exact source

[webkit/revision](revision) pins our [fork of WPE WebKit for 32-bit ARM](https://github.com/jabza/webkit-wpe-arm32) at an exact Git commit. It's always a state of that repository's `main`, so whatever we change in the engine goes there first, by a pull request, where other projects get it too. Its `arm32/UPSTREAM` records WebKit `5bc83b47b348071004f7a448ad3b07b684ffebe4 2.54.6+4`. The shared tree includes the ARM32 compiler work, optional Capstone support, the GCC JSSet include and the Snapdragon 205 preset. The [earlier OX62 patch tests](../docs/ox62-feedback.md) are historical.

Run these commands in the [Linux development environment](../docs/development.md) from the OpenFlip checkout. Use a Linux filesystem for `WORK`. For a local build, you can set `OPENFLIP_WEBKIT_REPO` to an absolute path to a Git repository containing the pinned commit.

```sh
export WORK="${WORK:-$HOME/.cache/openflip}"
bash scripts/dev.sh web-source
```

[prepare-wpe.py](../scripts/prepare-wpe.py) fetches the commit by ID into a detached checkout without advancing branches or saving credentials. It verifies the upstream marker, required files and clean checkout, including ignored files, before publishing `$WORK/webkit-src/openflip-source.json`. Keep build outputs outside the source directory. If verification reports local changes, inspect the cache or use a fresh `WORK` directory.

| Input or output | Default path |
| --- | --- |
| Shared source | `$WORK/webkit-src/wpe-arm32-<full SHA>` |
| JavaScriptCore shell | `$WORK/build/jsc-<full SHA>` |
| WPE build | `$WORK/build/wpe-<full SHA>` |
| Separate Buildroot SDK | `$WORK/wpe-sdk` |

[web-paths.sh](../scripts/web-paths.sh) derives the first three paths from the pin. If overriding `JSC_OUT` or `WPE_OUT`, use a fresh output for each revision and toolchain.

## Reproduce the engine experiment

Install Git, Python 3.12+, Ruby with JSON and YAML, Ninja, gperf, CMake, Perl, qemu-arm and a recent Node with regular expression modifier support. Run the following in the same shell. The build chooses a job count from available cores and memory. Set `WEB_JOBS` to override it.

```sh
bash scripts/dev.sh jsc-compare
```

This target builds the standalone JavaScriptCore shell with the phone's Buildroot toolchain. It runs the [local fixture](../tests/web/engine.js) under Cortex-A7 QEMU and checks `openflip-engine.log` for Baseline, DFG and WebAssembly BBQ compilation. The [comparison runner](../tests/web/compare-arm32.py) verifies SHA-256 digests for two fixtures from `arm32/test` before comparing ARM results with Node. It checks 1,500 regular expressions with regex JIT on and off and 300 generated Wasm programs. A pass emits `OPENFLIP_ARM32_COMPARE_OK`. This checks JavaScriptCore independently of WebCore, rendering, network access or handset memory use.

## First browser profile

Both builds load `arm32/profiles/msm8905.cmake`, which includes the shared ARM32 settings, followed by [OpenFlip's lean preset](lean.cmake). The target uses Cortex-A7, Thumb-2, NEON/VFPv4 and hard float. The shared `arm32/profiles/msm8905.env` enables regex JIT and sets an 8 MiB collection threshold. Apply those variables only to the web service or JSC test process. The heap can grow above that threshold. The [handset results](../docs/handset-tests.md) cover earlier engine builds.

For WPE, use the SDK's CMake toolchain and target prefix `/usr`. Keep the SDK stable while compiling. The runtime base target finalizes and audits its target tree before WebKit is installed.

```sh
bash scripts/dev.sh wpe-runtime-base
export WPE_TOOLCHAIN="$WORK/wpe-sdk/host/share/buildroot/toolchainfile.cmake"
bash scripts/dev.sh wpe-configure
bash scripts/dev.sh wpe
```

Configuration checks the generated feature header and prepares WPEPlatform's enum header. The full build is a separate step. This profile keeps the headless and Wayland backends, bubblewrap sandbox, JIT and Wasm. It excludes direct DRM presentation, WebGL, WebGPU, Cog and multimedia. Test startup, painting and keypad interaction on the matching ARM runtime before trying any website.

## The compiler

The browser is built by clang 20, for speed (`-O2`), against the SDK's
own C and C++ libraries. The fork's tests use clang as well. In the same Linux
environment:

```sh
sudo apt install clang-20 lld-20
```

The fork's `arm32/profiles/buildroot-clang.cmake` joins it to the SDK. The SDK's packages, the host and
the JavaScriptCore shell of `jsc-compare` stay with the SDK's GCC 16.
`WPE_COMPILER=gcc` builds the browser with that one too, if its output folder is new.

clang also gets the fork's `arm32/profiles/browsing.cmake`: counts of what WebKit does on real
pages, recorded in the emulated phone. It spends its effort there, and the linker keeps that
code together. A long article then takes 10% fewer instructions, and 27.8 MiB of WebKit in
memory instead of 37.0. The fork's
[BROWSING.md](https://github.com/jabza/webkit-wpe-arm32/blob/main/arm32/docs/BROWSING.md)
says what was visited and how to record it again. Another clang than 20 can use only a part of it.

Before, it was GCC 16 and `-Os`. WebKit's drawing library Skia alone, built three
ways for the Cortex-A7. Millions of instructions for one picture of 240 × 320, counted
under QEMU 9.2 with its `insn` plugin. All three draw the same pixels:

| What is drawn | GCC `-Os` | GCC `-O2` | clang `-O2` | Fewer |
| --- | --- | --- | --- | --- |
| 4 rounded cards with shadow and border | 3.73 | 1.02 | 0.70 | 5.3 times |
| A gradient over the whole screen | 9.36 | 9.66 | 1.98 | 4.7 |
| A picture at 120 × 80, scaled down | 7.84 | 7.65 | 2.78 | 2.8 |
| A picture at 240 × 160 | 6.38 | 6.03 | 2.38 | 2.7 |
| Plain boxes | 0.72 | 0.34 | 0.28 | 2.6 |
| 40 icons | 2.69 | 2.23 | 1.83 | 1.5 |
| A screen full of text | 1.63 | 1.47 | 1.24 | 1.3 |
| A half transparent menu | 1.17 | 0.95 | 1.00 | 1.2 |
| Size of that program's code, MB | 1.75 | 2.10 | 1.73 | |

Skia's makers write its inner loops for clang. Instructions aren't seconds: nobody has
timed this on the phone yet.

## Optional graphics and video trial

The [handset trial](../docs/web-handset-trial.md) starts with Wikipedia.
Use `WPE_PLAYBACK=1` for the isolated Mesa FD304 and GStreamer build.
Its SDK and Ninja output stay separate from the first browser. Site-facing
WebGL, WebGPU and WebRTC remain disabled in both profiles.

After a playback build, run the in-page video test from the same checkout.

```sh
bash scripts/web-qemu.sh playback
```

It plays a generated one-second VP8 and Opus clip three times in a sandboxed
page: as a file, through Media Source Extensions and with sound on. The
[page](../tests/web/media-page.html) must report the end of each clip and the
[host](../tests/web/media-host.c) must see its colour bars move in the RGB565
frame. It emits `OPENFLIP_WPE_MEDIA_OK`. The guest has no sound card, so this
says nothing about audible output or frame rate on the phone. To see where
playback stops, set `WEB_GST_DEBUG`, for example to `webkitmse*:5`.

## Test the foreground process

The separate Buildroot SDK under `$WORK/wpe-sdk` provides matching ARM libraries
and build tools. Leave the minimal phone SDK and all ordinary RAM images offline.
Build the ordinary [QEMU kernel and root filesystem](../docs/development.md) first.
The commands below use the revision-specific WPE output by default. Keep any
explicit `WPE_OUT` override consistent with the preceding build.

```sh
python3 -B scripts/web-host-check.py --sdk "$WORK/wpe-sdk" --tool
bash scripts/web-qemu.sh helpers
# After the matching WPE library and helpers have finished linking
bash scripts/web-qemu.sh offline
```

The first command cross-compiles the real host and keypad adapter without linking.
The other commands create disposable, read-only SquashFS disks for a dual-core
Cortex-A7 with 512 MiB of RAM and no network interface. Both start systemd.
The helper disk tests TLS modules, fonts, keymaps, bubblewrap, D-Bus proxying
and the exact socket and service units. Its two-frame fixture runs as UID 988,
checks the three private directories and exchanges a full RGB565 frame, a Down
key and a second frame with a separate client. It emits `OPENFLIP_WEB_SOCKET_OK`.
The helper guest also checks separate SQLite cookie stores across process
restarts, aggregate memory and CPU settings, the Linux freezer, single-service
admission and watchdog recovery. It does not start WPE.

The offline disk requires the matching WebKit build, a passed runtime audit
and the WPE paint test. The separate [keypad probe](../native/web/tool-probe.c)
then opens the service with the local `offline` ID. It waits for the calculator's
grey background, goes to the field with Down and OK, types 19, goes to the button
with Down and OK, and checks for a green result drawn by the page after
WebAssembly adds 23. Only this path in the guest can earn
`OPENFLIP_WEB_TOOL_OK`. Neither test connects to a website.

On the phone `openflip-shell --web-trial` opens the host when a web tool opens.
The [web tool guide](../docs/web-tool-host.md) has the keys, the messages between
the two and the rules for sites. A site counts as working only after someone used
it on the phone.

## Run the host on a PC

Linux with WPE WebKit 2.54 and its headers, such as `libwpewebkit-2.0-dev` in
Debian sid, runs the same host and the same shell against real sites. Use an
account other than root.

```sh
python3 scripts/web-pc.py /tmp/web.sock &
make pc
"${WORK:-$HOME/.cache/openflip}/pc/openflip-shell" --keys web=/tmp/web.sock tool=uber ok +5000 =uber
```

This opens Uber, presses OK on Trip, waits five seconds and writes the screen to
`uber.rgb565`. It shows layout and keys. It says nothing about speed or memory on
the phone, and 64-bit WebKit has other compilers.

Keep the host and all helpers in a single systemd service cgroup. Measure total resident memory and call latency with the modem online before deciding runtime limits. User-mode QEMU has the host's memory budget and cannot answer the 512 MB question.
