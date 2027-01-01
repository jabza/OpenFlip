#!/usr/bin/env bash
# Build files only. No USB operations, block-device access or flashing.
set -euo pipefail
work=$1
src="$work/phone"
python3 scripts/phone-sources.py "$src"
stage=$(mktemp -d "$work/probe-build.XXXXXXXX")
root="$stage/initfs"
mkdir -p "$root"/{bin,dev,sys,proc,screens,lib/firmware,modules}
python3 scripts/storage-map.py > "$stage/storage-map.h"
cc -std=c11 -Wall -Wextra -Werror -Os -DSTORAGE_TEST -I"$stage" native/probe/storage.c -o "$stage/storage-test"
python3 tests/storage-probe.py "$stage/storage-test"
python3 -B tests/power.py
for tool in init input display serial; do
    output="$root/bin/openflip-$tool"
    sources=("native/probe/$tool.c")
    if [[ $tool == init ]]; then
        output="$root/init"
        sources+=(native/probe/storage.c)
    fi
    arm-linux-gnueabihf-gcc -std=c11 -Wall -Wextra -Werror -Os -static -s \
        -mcpu=cortex-a7 -mfloat-abi=hard -mfpu=neon-vfpv4 -I"$stage" "${sources[@]}" -o "$output"
done
cp out/frames/{splash,probe}.rgb565 "$root/screens/"
if [[ ${2:-} == --system ]]; then
    python3 scripts/phone-system.py "$work/rootfs/target" "$root"
    cp "$src/nokia,beatles-gc9305-ext-panel.bin" "$root/lib/firmware/"
    install -m 755 "$work/openflip-shell" "$root/bin/openflip-shell"
    unit="$root/usr/lib/systemd/system/openflip"
    sed -e 's/--handset/--self-test/' -e 's/Output=null/Output=tty/' -e 's/Error=null/Error=tty/' \
        "$unit.service" > "$unit-test.service"
elif [[ ${2:-} == --ui ]]; then
    "$work/rootfs/host/bin/arm-linux-gcc" -std=c11 -Wall -Wextra -Werror -Os -static -s \
        -I"$work/lvgl-9.4.0" -I"$work" -Inative -DLV_CONF_INCLUDE_SIMPLE \
        -DLV_LVGL_H_INCLUDE_SIMPLE native/shell.c native/handset.c native/cover.c native/power.c native/vt323_*.c native/ink_*.c \
        "$work/lvgl-arm/lib/liblvgl.a" -lm -o "$root/bin/openflip-shell"
fi
cp "$src/nokia,beatles-gc9305-panel.bin" "$root/lib/firmware/"
while read -r sha name; do
    if [[ $name == keyboard/squashfs.ko && ${3:-} != --squashfs ]]; then continue; fi
    if [[ $name == *.ko ]]; then cp "$src/$name" "$root/modules/"; fi
done < board/nokia-beatles/inputs.sha256
mkdir -p "$root/usr/share/licenses/openflip"
cp simulator/{GPL-3.0.txt,fonts/INK-OFL.txt,fonts/OFL.txt} "$work/lvgl-9.4.0/LICENCE.txt" "$root/usr/share/licenses/openflip/"
if [[ ${3:-} == --squashfs ]]; then
    [[ $2 == --system ]]
    mv "$root/bin/openflip-shell" "$root/usr/bin/openflip-shell"
    ln -s ../usr/bin/openflip-shell "$root/bin/openflip-shell"
    mv "$root/usr" "$stage/usr"
    mkdir "$root/usr"
    "$work/rootfs/host/bin/mksquashfs" "$stage/usr" "$root/usr.squashfs" \
        -noappend -no-progress -quiet -no-xattrs -all-root -all-time 0 -mkfs-time 0 \
        -comp xz -b 128K -processors 2
    echo "Read-only handset /usr $(stat -c %s "$root/usr.squashfs") bytes"
fi
# This RAM disk contains no command interpreter, disk tools, modem firmware or device secrets.
(
    cd "$root"
    find . -exec touch -h -d @0 {} +
    find . -print0 | LC_ALL=C sort -z | cpio --null -o -H newc --owner=0:0 --reproducible | gzip -n -9 > "$stage/initramfs.gz"
)
log="$work/qemu-probe.log"
timeout 60s qemu-system-arm -M virt -cpu cortex-a7 -smp 2 -m 512M -nic none \
    -nographic -monitor none -no-reboot -kernel "$work/kernel/arch/arm/boot/zImage" \
    -initrd "$stage/initramfs.gz" -append "console=ttyAMA0,115200 rdinit=/init panic=1" > "$log" 2>&1 || { tail -30 "$log"; exit 1; }
for marker in OPENFLIP_INPUT_OK OPENFLIP_DISPLAY_OK OPENFLIP_PROBE_OK 'reboot: Power down'; do
    grep -F "$marker" "$log" || { tail -30 "$log"; exit 1; }
done
if grep -Eq 'Kernel panic|Oops:|BUG:|Out of memory:|OPENFLIP_PROBE_FAIL' "$log"; then exit 1; fi
if [[ ${2:-} == --system ]]; then
    if [[ ${3:-} == --squashfs ]]; then grep -F OPENFLIP_USR_RO_OK "$log"; fi
    grep -F 'org.freedesktop.DBus' "$log"
    grep -F 'OPENFLIP_SYSTEMD_OK' "$log"
fi
if [[ ${2:-} == --ui || ${2:-} == --system ]]; then
    grep -F OPENFLIP_HANDSET_UI_OK "$log"
    grep -F OPENFLIP_LVGL_OK "$log"
fi
phone2="$stage/phone-2core"
mkdir "$phone2"
cp "$src"/{System.map,vmlinuz,qcom-msm8905-nokia-beatles.dtb} "$phone2/"
# Keep all four nodes for the stock loader, with only the two fitted cores usable.
for core in 2 3; do
    fdtput -t s "$phone2/qcom-msm8905-nokia-beatles.dtb" "/cpus/cpu@$core" status fail
done
python3 scripts/phone-image.py "$phone2" "$stage/initramfs.gz" "$stage"
image=OpenFlip-nokia-beatles-ram-test.img
timeout 45s python3 tests/phone-handoff.py "$stage/$image"
out=out/nokia-beatles
if [[ ${2:-} == --ui || ${2:-} == --system ]]; then
    timeout 45s python3 tests/phone-handoff.py --lk2nd "$stage/$image"
    if [[ $2 == --system ]]; then out="$out/system"; else out="$out/interactive"; fi
    if [[ ${3:-} == --squashfs ]]; then out="out/nokia-beatles/squashfs"; fi
fi
mkdir -p "$out"
cp "$stage/$image" "$stage/SHA256SUMS" "$out/"
if [[ ${2:-} == --boot-probe ]]; then
    python3 scripts/phone-image.py --boot-probe "$phone2" "$stage/initramfs.gz" "$stage/boot-probe"
    image=OpenFlip-nokia-beatles-boot-probe.img
    timeout 45s python3 tests/phone-handoff.py "$stage/boot-probe/$image"
    timeout 45s python3 tests/phone-handoff.py --lk2nd "$stage/boot-probe/$image"
    mkdir -p out/nokia-beatles/boot-probe
    cp "$stage/boot-probe/$image" "$stage/boot-probe/SHA256SUMS" out/nokia-beatles/boot-probe/
fi
