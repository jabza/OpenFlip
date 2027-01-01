#!/usr/bin/env bash
# Build just the reviewed external V4L2 module. No loader or device access.
set -euo pipefail
[[ $# == 2 || $# == 3 ]] || { echo "Usage: $0 WORK --fetch | WORK KERNEL NEW_DIRECTORY" >&2; exit 2; }
export WORK
WORK=$(realpath -e "$1")
revision=8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5
digest=ead3ea4b8f575d9822c514e143f03032c87371289f5f676cdd5c02f781aaafae
cache="$WORK/camera-$revision"
src="$cache/msm8905-cam.c"
verify() { echo "$digest  $1" | sha256sum --check --status || { echo 'Wrong camera source digest' >&2; exit 1; }; }
if [[ $2 == --fetch ]]; then
    [[ $# == 2 && ! -L $cache ]]
    mkdir -p "$cache"
    if [[ ! -e $src && ! -L $src ]]; then
        tmp=$(mktemp "$cache/source.XXXXXXXX")
        trap 'rm -f -- "$tmp"' EXIT
        curl --fail --silent --show-error --proto '=https' --max-time 45 --max-filesize 131072 \
            "https://code.luxferre.top/luxferre/bananarchy/raw/commit/$revision/src/msm8905-cam/msm8905-cam.c" -o "$tmp"
        verify "$tmp"
        mv -n "$tmp" "$src"
    fi
    [[ -f $src && ! -L $src ]]
    verify "$src"
    echo "OPENFLIP_CAMERA_SOURCE_OK $revision"
    exit 0
fi
[[ $# == 3 && -f $src && ! -L $src ]] || { echo "Run bash scripts/camera-module.sh WORK --fetch" >&2; exit 1; }
kernel=$(realpath -e "$2")
[[ $(<"$kernel/include/config/kernel.release") == 6.18.71-openflip ]]
for name in VIDEO_DEV MEDIA_SUPPORT MODULES DMA_CMA REGULATOR; do
    grep -Fxq "CONFIG_$name=y" "$kernel/.config"
done
# No simultaneous upstream CAMSS, alternate camera bus or SMMU driver.
if grep -Eq '^CONFIG_(VIDEO_QCOM_CAMSS|I2C_QUP|ARM_SMMU|QCOM_IOMMU|I2C_QCOM_CCI)=[ym]$' "$kernel/.config"; then
    echo "Recheck camera hardware ownership before using this profile" >&2
    exit 1
fi
mkdir "$3"
out=$(realpath -e "$3")
install -m 0644 "$src" "$out/msm8905-cam.c"
verify "$out/msm8905-cam.c"
patch --batch --fuzz=0 -p1 -d "$out" < board/nokia-beatles/camera/beatles.patch
echo 'obj-m += msm8905-cam.o' > "$out/Makefile"
bash scripts/dev.sh -s -C "$kernel" M="$out" ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- modules
info=$(readelf -p .modinfo "$out/msm8905-cam.ko")
grep -Eq 'vermagic=6\.18\.71-openflip .*ARMv7' <<< "$info"
grep -Eq 'name=msm8905_cam$' <<< "$info"
grep -Eq 'depends=$' <<< "$info"
echo "OPENFLIP_CAMERA_MODULE_OK $revision"
