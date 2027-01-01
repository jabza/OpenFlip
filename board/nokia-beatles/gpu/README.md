# Adreno 304 RAM experiment

Opt-in Linux 6.18.71 driver port for the Nokia 2720 Flip. No production
build uses this patch or fragment. No boot, GPU or browser result is claimed.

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
bash tests/web/renderer-trial.sh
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
test user. The handset image has no shell, so keep the shell-based
renderer trial in the lab environment. Require the shader readback and
both correct DMA-BUF paints there before selecting a node for Browser.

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
