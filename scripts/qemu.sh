#!/usr/bin/env bash
set -euo pipefail
work=$1
case "$2" in
    early)
        args=(-initrd "$work/kernel/probe.cpio")
        cmdline="rdinit=/init"
        marker=OPENFLIP_EARLY_OK ;;
    systemd)
        args=(-drive "file=$work/rootfs/images/rootfs.ext4,format=raw,if=none,id=root,snapshot=on"
              -device virtio-blk-device,drive=root)
        cmdline="root=/dev/vda rw rootwait openflip.test=1 systemd.show_status=1 systemd.getty_auto=no"
        marker=OPENFLIP_SMOKE_OK ;;
    squashfs)
        image="$work/rootfs/images/rootfs.squashfs"
        echo "OpenFlip development root $(stat -c %s "$image") bytes"
        args=(-drive "file=$image,format=raw,if=none,id=root,readonly=on"
              -device virtio-blk-device,drive=root)
        cmdline="root=/dev/vda rootfstype=squashfs ro rootwait openflip.test=1 openflip.readonly=1 systemd.show_status=1 systemd.getty_auto=no"
        marker=OPENFLIP_SMOKE_OK ;;
    *) exit 2 ;;
esac
log="$work/qemu-$2.log"
timeout 180s qemu-system-arm -M virt -cpu cortex-a7 -smp 2 -m 512M \
    -nic none -nographic -monitor none -no-reboot -device virtio-rng-device \
    -kernel "$work/kernel/arch/arm/boot/zImage" "${args[@]}" \
    -append "console=ttyAMA0,115200 panic=1 $cmdline" 2>&1 | tee "$log"
grep -Fq "$marker" "$log"
if [[ $2 != early ]]; then grep -Fq OPENFLIP_LVGL_OK "$log"; fi
if [[ $2 == squashfs ]]; then grep -Fq OPENFLIP_READONLY_OK "$log"; fi
grep -Fq 'reboot: Power down' "$log"
if grep -Eq 'Kernel panic|Oops:|BUG:|Out of memory:|FAILED' "$log"; then exit 1; fi
