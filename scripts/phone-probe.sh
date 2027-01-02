#!/usr/bin/env bash
# Build files only. No USB operations, block-device access or flashing.
set -euo pipefail
work=$1
src="$work/phone"
mode=${4:-}
kernel="$work/kernel/arch/arm/boot/zImage"
builtin=false
web=false
if [[ -n ${OPENFLIP_WEB_WORK:-} ]]; then
    [[ $mode == cover-driver && -f "$work/web.private" ]]
    web=true
fi
wifi_sources=()
if [[ -n ${OPENFLIP_WIFI_TARGET:-} ]]; then
    [[ $web == true && -f "$work/wifi.private" ]]
    wifi_sources=(-DOPENFLIP_WIFI native/probe/radio-inventory.c native/probe/wifi.c)
    if [[ -f "$work/video-test.private" ]]; then wifi_sources+=(-DOPENFLIP_VIDEO_TEST); fi
    if [[ -d "$work/camera" ]]; then wifi_sources+=(-DOPENFLIP_CAMERA); fi
fi
screen=false
if [[ -f "$work/vadc-screen.private" ]]; then
    [[ -f "$work/vadc.private" ]]
    screen=true
fi
vadc=false
if [[ -f "$work/vadc.private" ]]; then
    [[ $mode == cover-driver && $web == false && $2 == --system && $3 == --squashfs ]]
    vadc=true
fi
case "$mode" in
    cover-driver) builtin=true; [[ -f "$work/cover-driver.private" ]] ;;
    cover) builtin=true; kernel="${OPENFLIP_COVER_KERNEL_DIR:-$work/kernel-beatles-cover}/arch/arm/boot/zImage" ;;
    parity) builtin=true; kernel="$work/kernel-beatles/arch/arm/boot/zImage" ;;
    inventory) python3 -B tests/radio-inventory.py ;;
    firmware) [[ $2 == --copy && $3 == --readonly ]] ;;
    trial|'') ;;
    *) exit 2 ;;
esac
if [[ -n $mode && $mode != firmware ]]; then [[ $2 == --system && $3 == --squashfs ]]; fi
if [[ $mode != cover-driver ]]; then python3 scripts/phone-sources.py "$src"; fi
stage=$(mktemp -d "$work/probe-build.XXXXXXXX")
if [[ $mode == cover-driver ]]; then
    python3 -B scripts/cover-driver-dt.py "$src" "$stage/cover.dtb"
fi
root="$stage/initfs"
mkdir -p "$root"/{bin,dev,sys,proc,screens,lib/firmware,modules}
python3 scripts/storage-map.py > "$stage/storage-map.h"
cc -std=c11 -Wall -Wextra -Werror -Os -DSTORAGE_TEST -I"$stage" native/probe/storage.c -o "$stage/storage-test"
python3 tests/storage-probe.py "$stage/storage-test"
python3 -B tests/power.py
cc -std=c11 -Wall -Wextra -Werror -Os tests/cover-formats.c -o "$stage/cover-formats"
"$stage/cover-formats"
for tool in init input display serial; do
    output="$root/bin/openflip-$tool"
    sources=("native/probe/$tool.c")
    if [[ $tool == init ]]; then
        output="$root/init"
        sources+=(native/probe/storage.c)
        if [[ $mode == firmware ]]; then
            python3 -c 'import secrets; print(secrets.token_hex(16))' > "$stage/copy-token"
            printf '#define COPY_TOKEN "%s"\n' "$(cat "$stage/copy-token")" > "$stage/copy-token.h"
            sources+=(-DOPENFLIP_FIRMWARE_COPY native/probe/firmware-copy.c)
        elif [[ $mode == inventory ]]; then
            sources+=(-DOPENFLIP_RADIO_INVENTORY native/probe/radio-inventory.c)
        elif $builtin; then
            sources+=(-DOPENFLIP_PARITY)
            if $vadc; then sources+=(-DOPENFLIP_VADC); fi
            if $screen; then sources+=(-DOPENFLIP_VADC_SCREEN native/probe/voltage.c native/power.c); fi
            if [[ $mode == cover-driver ]]; then sources+=(-DOPENFLIP_COVER_DRIVER=1); fi
        fi
    fi
    arm-linux-gnueabihf-gcc -std=c11 -Wall -Wextra -Werror -Os -static -s \
        -mcpu=cortex-a7 -mfloat-abi=hard -mfpu=neon-vfpv4 -I"$stage" "${sources[@]}" -o "$output"
done
if $screen; then
    arm-linux-gnueabihf-gcc -std=c11 -Wall -Wextra -Werror -Os -static -s \
        -mcpu=cortex-a7 -mfloat-abi=hard -mfpu=neon-vfpv4 \
        native/probe/voltage-screen.c -o "$root/bin/openflip-voltage-screen"
elif $vadc; then
    arm-linux-gnueabihf-gcc -std=c11 -Wall -Wextra -Werror -Os -static -s \
        -mcpu=cortex-a7 -mfloat-abi=hard -mfpu=neon-vfpv4 \
        native/probe/voltage.c native/power.c -o "$root/bin/openflip-voltage"
fi
cp out/frames/{splash,probe}.rgb565 "$root/screens/"
if [[ ${2:-} == --system ]]; then
    python3 scripts/phone-system.py "$work/rootfs/target" "$root"
    if [[ $mode != parity ]]; then cp "$src/nokia,beatles-gc9305-ext-panel.bin" "$root/lib/firmware/"; fi
    install -m 755 "$work/openflip-shell" "$root/bin/openflip-shell"
    install -m 755 "$work/openflip-phone" "$root/bin/openflip-phone"
    qemu-arm -cpu cortex-a7 -L "$work/rootfs/staging" "$root/bin/openflip-phone" --self-test
    unit="$root/usr/lib/systemd/system/openflip"
    sed -e 's/--handset/--self-test/' -e 's/Output=null/Output=tty/' -e 's/Error=null/Error=tty/' \
        -e '/^ExecStartPre=/a ExecStartPre=/usr/bin/dbus-send --system --print-reply --dest=org.openflip.Phone1 /org/openflip/Phone1 org.openflip.Phone1.GetStatus' \
        "$unit.service" > "$unit-test.service"
    if [[ $mode == parity ]]; then
        sed -i -e 's/--handset$/--quick/' -e 's/^RuntimeMaxSec=315s$/RuntimeMaxSec=60s/' "$unit.service"
        grep -Fxq 'ExecStart=/bin/openflip-shell --quick' "$unit.service"
        grep -Fxq 'RuntimeMaxSec=60s' "$unit.service"
    fi
    if $web; then
        bash scripts/phone-web.sh "$OPENFLIP_WEB_WORK" "$root" "$work/kernel"
        if [[ -f "$work/wifi.private" ]]; then
            [[ ${#wifi_sources[@]} -gt 0 ]]
            # With Wi-Fi every web tool may go online. Without it they would only fail.
            sed -i '/^OPENFLIP_OFFLINE_TRIAL=1$/d' "$root/etc/openflip-web.env"
            sed -i 's/^RuntimeMaxSec=75s$/RuntimeMaxSec=3615s/' "$root/usr/lib/systemd/system/openflip.service"
            for helper in wifi-connect wifi-lease; do
                binary="openflip-$helper"
                if [[ $helper == wifi-lease ]]; then binary=openflip-lease; fi
                "$work/rootfs/host/bin/arm-linux-gcc" -std=c11 -D_FILE_OFFSET_BITS=64 -Os -Wall -Wextra -Werror \
                    "native/probe/$helper.c" -o "$root/usr/bin/$binary"
                chmod 0700 "$root/usr/bin/$binary"
            done
            install -d "$root/usr/lib/openflip-wifi"
            install -m 0644 "$work/wifi-modules/"*.ko "$root/usr/lib/openflip-wifi/"
            if [[ -d "$work/camera" ]]; then
                install -Dm644 "$work/camera/msm8905-cam.ko" "$root/usr/lib/openflip-camera/msm8905-cam.ko"
            fi
            install -m 0644 "$OPENFLIP_WIFI_TARGET/lib/firmware/"regulatory.db{,.p7s} "$root/lib/firmware/"
        fi
    fi
    if [[ $mode == trial ]]; then
        sed -i -e 's/--handset$/--trial/' -e '/^RuntimeMaxSec=/d' "$unit.service"
        grep -Fxq 'ExecStart=/bin/openflip-shell --trial' "$unit.service"
        if grep -q '^RuntimeMaxSec=' "$unit.service"; then exit 1; fi
    fi
elif [[ ${2:-} == --ui ]]; then
    # Static initramfs diagnostic without systemd or a system bus.
    "$work/rootfs/host/bin/arm-linux-gcc" -std=c11 -Wall -Wextra -Werror -Os -static -s \
        -I"$work/lvgl-9.4.0" -I"$work" -Inative -DLV_CONF_INCLUDE_SIMPLE -DOPENFLIP_NO_SYSTEM_BUS \
        -DLV_LVGL_H_INCLUDE_SIMPLE $(ls native/*.c native/{tools,ui}/*.c native/phone/{fake,match}.c native/{hue,device}/fake.c native/update/{fake,label}.c | grep -v '/wifi-\|/platform\(-alert\)\?\.c') \
        "$work/lvgl-arm/lib/liblvgl.a" -lm -o "$root/bin/openflip-shell"
fi
cp "$src/nokia,beatles-gc9305-panel.bin" "$root/lib/firmware/"
while read -r sha name; do
    if $builtin; then continue; fi
    if [[ $name == keyboard/squashfs.ko && ${3:-} != --squashfs ]]; then continue; fi
    if [[ $name == *.ko ]]; then cp "$src/$name" "$root/modules/"; fi
done < board/nokia-beatles/inputs.sha256
mkdir -p "$root/usr/share/licenses/openflip"
cp simulator/{GPL-3.0.txt,fonts/OFL.txt} native/ui/LICENSES.md "$work/lvgl-9.4.0/LICENCE.txt" "$root/usr/share/licenses/openflip/"
if [[ ${3:-} == --squashfs ]]; then
    [[ $2 == --system ]]
    mv "$root/bin/openflip-shell" "$root/usr/bin/openflip-shell"
    ln -s ../usr/bin/openflip-shell "$root/bin/openflip-shell"
    if [[ -f "$work/wifi.private" ]]; then
        install -Dm644 "$work/qr/quirc.LICENSE" "$root/usr/share/licenses/quirc/LICENSE"
        python3 -B scripts/wifi-userspace.py --target "$root" --connectivity "$OPENFLIP_WIFI_TARGET" \
            --base "$(realpath -e "$work/rootfs/target")"
        if [[ -f "$work/video-test.private" ]]; then
            python3 -B scripts/stage-video-test.py --sdk "$OPENFLIP_WEB_WORK/wpe-sdk-playback" --root "$root"
        fi
    fi
    mv "$root/usr" "$stage/usr"
    mkdir "$root/usr"
    "$work/rootfs/host/bin/mksquashfs" "$stage/usr" "$root/usr.squashfs" \
        -noappend -no-progress -quiet -no-xattrs -all-root -all-time 0 -mkfs-time 0 \
        -comp xz -b 128K -processors 2
    if $web; then
        mv "$root/usr.squashfs" "$stage/usr.squashfs"
        (cd "$stage" && sha256sum usr.squashfs > usr.squashfs.sha256)
        printf '#define OPENFLIP_WEB_BYTES %s\n#define OPENFLIP_WEB_SHA256 "%s"\n' \
            "$(stat -c %s "$stage/usr.squashfs")" "$(cut -d' ' -f1 "$stage/usr.squashfs.sha256")" \
            > "$stage/web-ram-config.h"
        arm-linux-gnueabihf-gcc -std=c11 -Wall -Wextra -Werror -Os -static -s \
            -mcpu=cortex-a7 -mfloat-abi=hard -mfpu=neon-vfpv4 -I"$stage" \
            -DOPENFLIP_WEB_RAM -DOPENFLIP_PARITY -DOPENFLIP_COVER_DRIVER=1 \
            native/probe/{init,storage,web-ram,voltage}.c native/power.c "${wifi_sources[@]}" -o "$root/init"
        cat "$stage/usr.squashfs.sha256"
    else
        echo "Read-only handset /usr $(stat -c %s "$root/usr.squashfs") bytes"
    fi
fi
# No shell, modem firmware or device secrets. Only the standalone firmware
# variant contains the fixed read-only copy routine and a per-build token.
(
    cd "$root"
    find . -exec touch -h -d @0 {} +
    find . -print0 | LC_ALL=C sort -z | cpio --null -o -H newc --owner=0:0 --reproducible | gzip -n -9 > "$stage/initramfs.gz"
)
log="$work/qemu-probe.log"
drives=()
limit=60s
if $web; then
    limit=160s
    drives=(-drive "if=none,id=web,file=$stage/usr.squashfs,format=raw,readonly=on" -device virtio-blk-device,drive=web)
fi
timeout "$limit" qemu-system-arm "${drives[@]}" -M virt -cpu cortex-a7 -smp 2 -m 512M -nic none \
    -nographic -monitor none -no-reboot -kernel "$kernel" \
    -initrd "$stage/initramfs.gz" -append "console=ttyAMA0,115200 rdinit=/init panic=1" > "$log" 2>&1 || { tail -30 "$log"; exit 1; }
for marker in OPENFLIP_INPUT_OK OPENFLIP_DISPLAY_OK OPENFLIP_PROBE_OK 'reboot: Power down'; do
    grep -F "$marker" "$log" || { tail -30 "$log"; exit 1; }
done
if grep -Eq 'Kernel panic|Oops:|BUG:|Out of memory:|OPENFLIP_PROBE_FAIL' "$log"; then exit 1; fi
if [[ ${2:-} == --system ]]; then
    if $web; then
        grep -F OPENFLIP_WIKIPEDIA_SNAPSHOT_OK "$log"
        grep -F OPENFLIP_WEB_TOOL_OK "$log"
    fi
    if [[ $mode == trial ]]; then grep -F OPENFLIP_TRIAL_UI_OK "$log"; fi
    if $builtin; then grep -F OPENFLIP_PARITY_OK "$log"; fi
    if [[ ${3:-} == --squashfs ]]; then grep -F OPENFLIP_USR_RO_OK "$log"; fi
    grep -F 'org.freedesktop.DBus' "$log"
    # The offline modem service must never claim registration or signal.
    grep -Fq 'boolean false' "$log" && [[ $(grep -Fc 'int32 -1' "$log") == 4 ]] || { tail -30 "$log"; exit 1; }
    echo OPENFLIP_PHONE_OFFLINE_OK
    grep -F 'OPENFLIP_SYSTEMD_OK' "$log"
fi
if [[ ${2:-} == --ui || ${2:-} == --system ]]; then
    grep -F OPENFLIP_LVGL_OK "$log"
    # The phone's own program has no simulated calls and texts. Its screens are
    # checked in the test program, from the same sources.
    screens="$work/screens.log"
    qemu-arm -cpu cortex-a7 -L "$work/rootfs/staging" "$work/openflip-shell-test" --self-test > "$screens" 2>&1 || { tail -30 "$screens"; exit 1; }
    for marker in OPENFLIP_HANDSET_UI_OK OPENFLIP_WHATSAPP_ROUTE_OK OPENFLIP_WEB_TOOLS_OK; do
        grep -F "$marker" "$screens" || { tail -30 "$screens"; exit 1; }
    done
fi
phone2="$stage/phone-2core"
mkdir "$phone2"
dtb="$src/qcom-msm8905-nokia-beatles.dtb"
if [[ $mode == cover-driver ]]; then dtb="$stage/cover.dtb"; fi
cp "$dtb" "$phone2/qcom-msm8905-nokia-beatles.dtb"
if $builtin; then
    cp "$kernel" "$phone2/vmlinuz"
    cp "${kernel%/arch/arm/boot/zImage}/System.map" "$phone2/"
else
    cp "$src"/{System.map,vmlinuz} "$phone2/"
fi
# Keep all four nodes for the stock loader, with only the two fitted cores usable.
for core in 2 3; do
    fdtput -t s "$phone2/qcom-msm8905-nokia-beatles.dtb" "/cpus/cpu@$core" status fail
done
if $vadc || $web; then
    board="$phone2/qcom-msm8905-nokia-beatles.dtb"
    capture=()
    if [[ -f "$work/wifi.private" ]]; then capture=(--capture); fi
    python3 -B scripts/vadc-dt.py "${capture[@]}" --config "$work/kernel/.config" "$board" "$stage/voltage.dtb"
    cp "$stage/voltage.dtb" "$board"
    if $vadc; then grep -F OPENFLIP_VADC_NO_BATTERY_OK "$log"; fi
fi
python3 scripts/phone-image.py "$phone2" "$stage/initramfs.gz" "$stage"
image=OpenFlip-nokia-beatles-ram-test.img
timeout 45s python3 tests/phone-handoff.py "$stage/$image"
out=out/nokia-beatles
if [[ $mode == firmware ]]; then
    timeout 45s python3 tests/phone-handoff.py --lk2nd "$stage/$image"
    out="$out/firmware"
    mkdir -p "$out"
    install -m 600 "$stage/copy-token" "$out/"
fi
if [[ ${2:-} == --ui || ${2:-} == --system ]]; then
    timeout 45s python3 tests/phone-handoff.py --lk2nd "$stage/$image"
    if [[ $2 == --system ]]; then out="$out/system"; else out="$out/interactive"; fi
    if [[ ${3:-} == --squashfs ]]; then out="out/nokia-beatles/squashfs"; fi
    if [[ -n $mode ]]; then out="out/nokia-beatles/$mode"; fi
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
