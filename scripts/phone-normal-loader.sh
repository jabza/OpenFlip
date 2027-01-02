#!/usr/bin/env bash
# Offline build only. Reuses an existing local phone-loader.sh cache.
# Usage: bash scripts/phone-normal-loader.sh ~/.cache/openflip/lk2nd.<id> [--watchdog-test]
# --watchdog-test makes a second loader for RAM only, which hangs on purpose.
set -euo pipefail
cd "$(dirname "$0")/.."
cache=$(realpath "${1:?supply a local phone-loader.sh cache with its src directory}")
patch_dir="$PWD/board/nokia-beatles/normal-loader"
upstream=cf45aefd22d744b2bf9b39455afae697ce430063
board_patch="$cache/bootloader/lk2nd/nokia-beatles.patch"
stage=$(mktemp -d "$(dirname "$cache")/normal-loader.XXXXXXXX")
echo "Isolated offline build: $stage"
src="$stage/src"
build="$stage/build"
mkdir "$src"

# Extract only the pinned upstream files. Never edit the cached loader source.
export GIT_NO_LAZY_FETCH=1 GIT_NO_REPLACE_OBJECTS=1 GIT_ALLOW_PROTOCOL=file
git -C "$cache/src" archive --format=tar "$upstream" | tar -xf - -C "$src"
printf '%s  %s\n' 056bd5e47a468c7d7793b80cbc4dada2505f61e0b01dd50e382183329225a385 "$board_patch" | sha256sum -c -
patch -d "$src" -p1 --fuzz=0 --batch < "$board_patch"
python3 scripts/loader-splash.py "$src" out/frames/splash.rgb565
# Pin the exact insertion sites before applying zero-context changes.
(cd "$src" && sha256sum -c - <<'EOF'
0d3b3ea3c697479adb474bbc3a9f432291200a32d54e5a71bd1347730dfff9fd  app/aboot/aboot.c
b5eefaf743e847fab6f1385294c8a60b8c347b2bf96ae1058e979696f7d8ca50  platform/msm_shared/mmc_sdhci.c
EOF
)
for change in "$patch_dir"/000{1,2,3,4,5}-*.patch; do
    patch -d "$src" -p1 --fuzz=0 --batch < "$change"
done
cp "$patch_dir"/openflip-slot.[ch] native/boot/{slot,sha256}.[ch] native/boot/layout.h "$src/app/aboot/"
if [[ ${2:-} == --watchdog-test ]]; then
    sed -i '1i #define OPENFLIP_WATCHDOG_TEST 1' "$src/app/aboot/openflip-slot.c"
fi

# base.mk defines the force macro only when the make variable equals 1.
make -C "$src" -j2 TOOLCHAIN_PREFIX=arm-none-eabi- BUILDDIR="$build" \
    LK2ND_VERSION=openflip-beatles-normal DEBUG=2 LK2ND_FORCE_FASTBOOT=0 \
    'MKBOOTIMG_CMDLINE=lk2nd lk2nd.compatible=nokia,beatles lk2nd.display=on' \
    lk2nd-msm8909

if [[ ${2:-} == --watchdog-test ]]; then
    out=out/nokia-beatles/watchdog-test
    mkdir -p "$out"
    cp "$build/lk2nd.img" "$out/OpenFlip-lk2nd-watchdog.img"
    (cd "$out" && sha256sum OpenFlip-lk2nd-watchdog.img | tee SHA256SUMS)
    exit
fi
out=out/nokia-beatles/normal-loader
mkdir -p "$out"
cp "$build/lk2nd.img" "$stage/OpenFlip-lk2nd-normal.img"
cp "$build/config.h" "$stage/"
# objdump writes the temporary absolute filename on its second line.
sed '2s#^.*/lk:#lk:#' "$build/lk.sym" > "$stage/lk.sym"
# The state records must stay the only reason this loader writes to eMMC.
writers=$(arm-none-eabi-objdump -d "$build/lk" |
    awk '/^[0-9a-f]+ <.*>:$/{f=$2} /<(mmc_write|mmc_sdhci_write)>$/{print f $NF}' | sort -u | tr '\n' ' ')
if [[ $writers != '<mmc_write>:<mmc_sdhci_write> <record_write>:<mmc_write> ' ]]; then
    echo "Unexpected eMMC writer: $writers" >&2
    exit 1
fi
(cd "$stage" && sha256sum OpenFlip-lk2nd-normal.img config.h lk.sym > SHA256SUMS)
python3 scripts/check-normal-loader.py "$stage"
cp "$stage/OpenFlip-lk2nd-normal.img" "$stage/config.h" "$stage/lk.sym" "$stage/SHA256SUMS" "$out/"
python3 scripts/check-normal-loader.py
