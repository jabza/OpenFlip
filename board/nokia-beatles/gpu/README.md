# Adreno 304

The browser draws with this GPU by itself as soon as it has shown that it draws
right, and without it otherwise. Everything else the phone's own programs draw is
so little that handing it over would cost more than it saves.

**Nothing here has run on a phone yet.** What is known comes from Mesa's own driver
on a pretended Adreno 304, which takes the commands and draws nothing.

| | Where | State |
| --- | --- | --- |
| Kernel | [Patch 0312](../handset/patches/0312-a3xx-adreno-304.patch), module `msm` | Compiles |
| Mesa 26.2.8 | Freedreno with [our patch](../wpe-patches/mesa3d) for the FD304 | Starts on the pretended GPU: OpenGL ES 3.0 |
| WebKit | Skia and the compositor draw with OpenGL ES | The same pieces that a page is made of reach the pretended GPU |
| Switch | [openflip-web-gpu.service](../units/openflip-web-gpu.service), [web-gpu.sh](../handset/rootfs/usr/libexec/openflip/web-gpu.sh) | Tested on a made-up phone |

## What it saves

Processor instructions for one picture of 240 x 292, with the same Skia, once by
the processor (built with clang) and once by the GPU. Skia, Mesa and the C library
count. The kernel's part and the GPU's own time don't, so these aren't seconds.

| Piece of a page | Processor | GPU |
| --- | --- | --- |
| Photo, made smaller | 2.78 million | 0.03 million |
| Gradient | 1.98 | 0.03 |
| Cards with round corners and shadows | 0.70 | 0.19 |
| Plain areas | 0.28 | 0.15 |
| Text | 1.24 | 0.56 |
| Icons | 1.83 | 1.73 |
| A layer that shines through | 1.00 | 1.46 |

The first use of each kind costs 1 to 96 million once, as Mesa compiles a small
program for the GPU. Starting the driver costs 73 million.

## In the handset kernel

Patch 0312 is the RAM experiment's patch below with what a phone in daily use needs:

- The driver is a module, `msm`, without any display code. `modprobe msm`
  gives `/dev/dri/renderD128`. It needs no option on the command line.
- The GPU, its memory bus vote and the core rail's vote are off while nothing
  is drawn. Before, the memory bus stayed at its maximum from the first load.
- After a hang the GPU gets a real power cycle, since this model can't use the
  soft reset.
- The [board overlay](../handset/dt/30-video.dtso) stops at 307.2 MHz, slows
  the GPU down at 85 °C and switches the phone off at 100 °C, as the
  processor's zones do.

Linux doesn't load this module by itself, so a fault can't reach the boot.

The firmware is `qcom/a300_pm4.fw` and `qcom/a300_pfp.fw` from linux-firmware.
[gpu-firmware.py](../../../scripts/gpu-firmware.py) fetches both by their hash, with
the licence that lets everybody pass them on, when the browser's folder is made.
The render node belongs to the group `render`.

## In the browser

Opening the browser starts `openflip-web-gpu.service` first. It loads the module,
lets [openflip-gpu](../../../native/probe/gpu.c) draw a few pixels as the web user
and looks at each of them, once for every installed system. Then it writes
`OPENFLIP_WEB_RENDER_NODE` to `/run/openflip-gpu/env` for the browser.

The page's process draws into a buffer that the [host](../../../native/web/render.h)
maps. So only one process runs the driver, and the picture is copied once.

| What goes wrong | Then |
| --- | --- |
| No driver in this kernel | The processor draws |
| The check finds a wrong pixel, or takes 20 s | The processor draws until the next update |
| The phone hangs in the check | The same, after the restart |
| The page's process crashes, or a picture takes more than a second | The shell says so as after any crash, and the page goes on without the GPU |
| That, or a hang while the browser is open, twice in a row | The processor draws until the next update |

To try again before an update, delete `/var/lib/openflip/gpu` and run
`systemctl stop openflip-web-gpu`. To draw without the GPU for now, do the same and
write `BUILD_ID bad 2` into that file, with the system's `BUILD_ID` from `/etc/os-release`.

## Test it on a phone

As root from a cable console, in this order. Stop at the first that fails.

1. `modprobe msm; openflip-gpu` ends with `OPENFLIP_GPU_OK`. `dmesg` has no
   `gpu hw init failed` and no IOMMU fault.
2. `openflip-gpu speed` finds no wrong pixel. It tells what the same picture costs
   the GPU and the processor, and a second later the power says `suspended`.
3. `openflip-gpu programs` ends with `0 programs failed`. See
   [how long a program may be](#how-long-a-program-may-be).
4. `openflip-gpu long 600` draws for ten minutes. No picture is wrong or late, and
   the heat stays under 85 °C. Use the camera meanwhile, and let the phone
   sleep and wake once.
5. `openflip-web-speed` scrolls a page with and without the GPU.
   [How to build it](../../../docs/speed.md#measure-it).
6. Open the browser, Maps and a film.

## How long a program may be

Shadows of 3 pixels and larger came out smeared or not at all, and each cost about
two seconds: the GPU stopped, and the kernel reset it. This GPU holds half as long a
program in one piece as Mesa assumes, 64 units of four instructions instead of 128.
[Our patch](../wpe-patches/mesa3d/26.2.8/0002-freedreno-a304-holds-half-as-long-a-program.patch)
gives it the right number, and it loads longer ones in pieces. On the phone, on 2
January 2027, in the units of its two programs together:

| The driver's limit | Programs that stopped the GPU or drew nothing |
| --- | --- |
| 128, as Mesa has it | Each one tried from 74 to 122 |
| 96 | Each one tried from 74 to 94 |
| 64, as it is now | None, up to 242 |

With 64 the browser drew every field of [effects.html](../../../tests/web/effects.html)
right. One looks otherwise than the processor draws it: only the GPU blurs what is
behind a see-through box.

Its two programs also share the room for constants: 448 of four numbers each, where
Mesa counts on 512. On the phone a pair with 224 and 224 of its own, and a few that the
compiler adds, drew wrong colours. 224 with 200 was right, as was 220 with 220.
[Our second patch](../wpe-patches/mesa3d/26.2.8/0003-freedreno-a304-has-room-for-fewer-constants.patch)
lets each program have 224 with the added ones, and the compiler reads the rest from
memory. No page that we tried needs that many.

## Try a change of Mesa without a phone

Mesa has a stand-in for the kernel's driver, which says it has the chip you name and
draws nothing. So a crash shows, and a wrong picture doesn't. Buildroot has already
compiled the rest of it, with `$S` its `host/bin` and in `build/mesa3d-26.2.8/buildroot-build`:

```sh
eval "$S/arm-linux-gcc -shared -fPIC -O1 $(grep -m1 'ARGS = .*libfreedreno.a.p' build.ninja | grep -o -- " -D[^ ]*" | tr -d '\n')" \
    $($S/pkg-config --cflags libdrm) -I../include -I../src -Isrc ../src/drm-shim/*.c ../src/freedreno/drm-shim/*.c \
    src/util/libmesa_util.a src/util/libmesa_util_simd.a src/c11/impl/libmesa_util_c11.a -ldrm -lz -lm -o shim.so
```

Then in a root with the browser's libraries, under QEMU:
`LD_PRELOAD=/shim.so FD_GPU_ID=304 OPENFLIP_GPU_NO_NODE=1 OPENFLIP_GPU_ANY=1 openflip-gpu programs`.
It says that every program failed, and must not crash.

## RAM experiment

Opt-in Linux 6.18.71 driver port for the Nokia 2720 Flip.

The GPL-2.0-only patch adapts the three Adreno files from
[Bananarchy 0003, luxferre and contributors](https://code.luxferre.top/luxferre/bananarchy/src/commit/72137a97720d54c9964626e1c4cfac02924d126a/patches/kernel/0003-msm8909-adreno-304-gpu-support.patch)
(source SHA-256 `bfa96dd2bb143148141721fa461dee7729e95d641ce834d121c0424e1e91c615`).
It uses the 6.18 A3xx function table, chip ID `0x03000400`, 96 KiB GMEM,
the reference arbitration, clock gating and queue settings, and the A304
soft-reset exclusion. Linux 6.18 already has a separate GPU probe path
(`msm.separate_gpu_kms=1`). The older dummy DRM device and DT-only
IOMMU checks are omitted. The SPI display retains its existing driver.
The isolated fragment appends the standalone GPU parameter through
CONFIG_CMDLINE_EXTEND, preserving the loader's normal boot arguments.

## Offline object check

From the OpenFlip checkout, use a disposable, pristine Linux 6.18.71
source copy in `$SRC` and a new output directory in `$OUT`. Never point
these at the normal build. The existing SDK tools must be available.

```sh
set -eu
gpu=board/nokia-beatles/gpu
mkdir "$OUT"
patch -d "$SRC" -p1 -F 0 < "$gpu/0001-drm-msm-a304-linux-6.18.71.patch"
sed '/^# CONFIG_DRM_MSM is not set$/d' board/armv7/linux.config \
    board/nokia-beatles/linux-6.18.fragment > "$OUT/requested.config"
cat "$gpu/fd304.fragment" >> "$OUT/requested.config"
cp "$OUT/requested.config" "$OUT/.config"
km() { bash scripts/dev.sh -C "$SRC" O="$OUT" ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- -j4 "$@"; }
km olddefconfig
python3 -B scripts/check-config.py "$OUT/requested.config" "$OUT/.config"
km drivers/gpu/drm/msm/ drivers/iommu/arm/arm-smmu/qcom_iommu.o
```

## Offline preflight

Use the *playback* SDK containing the FD304 Mesa patch. The original
WPE SDK can contain Freedreno without this chip ID. The GBM loader
also needs the dynamically loaded usr/lib/gbm/dri_gbm.so from that
same SDK. A normal copy of usr/lib/*.so* misses this directory.

Run this read-only check with fdtget on PATH. Set OUT to the private
kernel output directory containing the complete ARM Image and zImage.
Use the actual final board DTB. The default firmware location is
$sdk/target/lib/firmware/qcom. The checks run independently and return
a failing status if any prerequisite is missing.

~~~sh
sdk="$WORK/wpe-sdk-playback"
python3 -B scripts/gpu-ram.py --sdk "$sdk" --kernel "$OUT" --dtb "$DTB" \
    --firmware "$A300_DIR" --pins "$A300_PINS"
python3 -B tests/test_gpu_ram.py
~~~

The supplied firmware directory must contain the uncompressed
a300_pm4.fw and a300_pfp.fw pair. Use an independently reviewed
SHA256SUMS file containing exactly the two basenames with two spaces
between each hex digest and its filename. This script does no fetching.

## Opt-in staging

Once the preflight passes, use a disposable, radio-free handset root
with the matching playback libraries and OpenFlip web host already
installed. Export WORK and WPE_OUT for the pinned playback build.
Add **--stage "$root"** to the preflight command after WPE installation
and before /usr is moved into SquashFS. This links the ARM GPU probe
and offline WPE form test, checks their dependencies and stages exactly
those two binaries, the matching GBM backend and the two pinned firmware
files. The step refuses existing destinations, a Wi-Fi profile or an
already enabled web render node. It leaves the web service unchanged.

This is a staging step only. The current boot verifier rejects extra
firmware. A separate reviewed RAM profile must pin the two additional
digests before use. Grant only the chosen DRM render node to the isolated
test user.

## Before any hardware trial

The pinned Beatles DTS already supplies the GPU, clocks, power domain,
OPPs and two non-secure IOMMU contexts. Its GPU thermal zone has only a
90 °C hot trip and no GPU cooling map. Validate passive throttling,
critical shutdown, idle power and reset recovery on this board first.
No thermal, OPP, charger or unrelated driver changes are included.

The preflight checks for a passive cooling map and critical trip in the
DTB. It cannot establish that the limits or hardware response are correct.
Verify IOMMU attachment, renderer identity, fences,
known-pixel readback and suspend/resume before testing WPE compositing.
Retain software fallback and keep WebGL disabled.
