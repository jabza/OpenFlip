#!/usr/bin/env bash
# Build a Nokia Beatles Fastboot diagnostic. No device access or installation.
# Usage: bash scripts/phone-loader.sh WORK [--fetch]
# --fetch only prepares the sources that phone-normal-loader.sh needs.
set -euo pipefail
cd "$(dirname "$0")/.."
work=${1:?supply a Linux build cache directory}
mkdir -p "$work"
stage=$(mktemp -d "$work/lk2nd.XXXXXXXX")
upstream=cf45aefd22d744b2bf9b39455afae697ce430063
board=8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5
base="https://code.luxferre.top/luxferre/bananarchy/raw/commit/$board"
fetch() {
    mkdir -p "$stage/$(dirname "$1")"
    curl -fsSL --retry 3 --max-time 90 "$base/$1" -o "$stage/$1"
    printf '%s  %s\n' "$2" "$stage/$1" | sha256sum -c -
}
fetch bootloader/lk2nd/nokia-beatles.patch 056bd5e47a468c7d7793b80cbc4dada2505f61e0b01dd50e382183329225a385
fetch bootloader/lk2nd/spi-panel-init.h b390b5e27fce349b8820c3f953b1698b198b9446b120ba56cb296447f980df73
fetch scripts/check-lk2nd-beatles.py 19621be22327eaface34a005253b063eb618070a40d0d41094d530c07a5b8899
src="$stage/src"
patch="$stage/bootloader/lk2nd/nokia-beatles.patch"
git init -q "$src"
git -C "$src" fetch --depth 1 https://github.com/msm8916-mainline/lk2nd.git "$upstream"
git -C "$src" switch --detach "$upstream"
if [[ ${2:-} == --fetch ]]; then
    echo "$stage"
    exit
fi
git -C "$src" apply --check "$patch"
git -C "$src" apply "$patch"
# Preserve the board port's diagnostic version string for identification.
make -C "$src" -j"${JOBS:-4}" TOOLCHAIN_PREFIX=arm-none-eabi- \
    LK2ND_VERSION=bananarchy-beatles-diag DEBUG=2 LK2ND_FORCE_FASTBOOT=1 \
    'MKBOOTIMG_CMDLINE=lk2nd lk2nd.compatible=nokia,beatles lk2nd.no-display' \
    lk2nd-msm8909
build="$src/build-lk2nd-msm8909"
python3 "$stage/scripts/check-lk2nd-beatles.py" --image "$build/lk2nd.img" \
    --patch "$patch" --expect-fastboot 1
# tests/phone-handoff.py --lk2nd models these specific build parameters.
for flag in 'ABOOT_IGNORE_BOOT_HEADER_ADDRS 1' 'ABOOT_FORCE_KERNEL_ADDR 0x80008000' \
            'ABOOT_FORCE_RAMDISK_ADDR 0x82700000' 'ABOOT_FORCE_TAGS_ADDR 0x82500000' \
            'LK2ND_FORCE_FASTBOOT 1'; do
    grep -Fx "#define $flag" "$build/config.h"
done
out=out/nokia-beatles/loader
mkdir -p "$out"
cp "$build/lk2nd.img" "$out/lk2nd-beatles-diag.img"
cp "$build/qcdt.img" "$stage/reference.qcdt"
# Build the branded variant separately. Keep all validated board DTBs.
python3 scripts/loader-splash.py "$src" out/frames/splash.rgb565
make -C "$src" -j"${JOBS:-4}" TOOLCHAIN_PREFIX=arm-none-eabi- \
    BUILDDIR="$stage/branded" LK2ND_VERSION=openflip-beatles-diag \
    DEBUG=2 LK2ND_FORCE_FASTBOOT=1 \
    'MKBOOTIMG_CMDLINE=lk2nd lk2nd.compatible=nokia,beatles lk2nd.display=on' \
    lk2nd-msm8909
python3 scripts/check-openflip-loader.py "$stage/branded/lk2nd.img" "$stage/reference.qcdt"
cp "$stage/branded/lk2nd.img" "$out/OpenFlip-lk2nd.img"
(cd "$out" && sha256sum lk2nd-beatles-diag.img OpenFlip-lk2nd.img | tee SHA256SUMS)
printf 'Isolated source and build retained at %s\n' "$stage"
