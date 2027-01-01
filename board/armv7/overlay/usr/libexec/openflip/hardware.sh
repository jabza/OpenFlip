#!/bin/sh
# Early diagnostic snapshot only. Never turn on radios or write device nodes.
set -eu
compatible=$(tr '\000' '\n' < /proc/device-tree/compatible)
case "$compatible" in
    linux,dummy-virt*) profile=qemu-virt ;;
    nokia,beatles*) profile=nokia-beatles ;;
    *) profile=unknown ;;
esac
{
    echo "profile=$profile"
    echo "arch=$(uname -m)"
    echo "kernel=$(uname -r)"
    echo "cpus=$(grep -c '^processor' /proc/cpuinfo)"
    for subsystem in input drm backlight power_supply; do
        count=0
        for device in /sys/class/"$subsystem"/*; do
            if [ -e "$device" ]; then count=$((count + 1)); fi
        done
        echo "$subsystem=$count"
    done
} > /run/openflip/hardware.tmp
mv /run/openflip/hardware.tmp /run/openflip/hardware
