#!/bin/sh
# Opt-in only. Configure a disposable QEMU guest on a point-to-point lab link.
# This helper must run before the unprivileged client, never on a handset.
set -eu
test "$(id -u)" = 0
test "$(uname -m)" = armv7l
grep -aq 'linux,dummy-virt' /proc/device-tree/compatible
grep -q ' / squashfs ro,' /proc/mounts
grep -q ' /run tmpfs ' /proc/mounts
test "$(cat /sys/block/vda/ro)" = 1
test "$(readlink /etc/resolv.conf)" = ../run/resolv.conf

role=
launch=
for option in $(cat /proc/cmdline); do
    case "$option" in
        openflip.webnet=*) test -z "$role"; role=${option#*=} ;;
        openflip.utc=*) test -z "$launch"; launch=${option#*=} ;;
    esac
done
case "$role" in
    client)  mac=52:54:00:4f:46:01; addr=192.0.2.15 ;;
    fixture) mac=52:54:00:4f:46:02; addr=192.0.2.2 ;;
    *) exit 2 ;;
esac
# Linux initializes realtime from QEMU's PL031. Compare against the separate
# launch epoch, and fail closed on clock drift. Do not set time over the link.
case "$launch" in ''|*[!0-9]*) exit 2 ;; esac
test "$launch" -ge 1735689600
test "$(cat /sys/class/rtc/rtc0/hctosys)" = 1
now=$(date -u +%s)
rtc=$(cat /sys/class/rtc/rtc0/since_epoch)
test "$now" -ge "$((launch - 2))" && test "$now" -le "$((launch + 120))" || exit 1
test "$now" -ge "$((rtc - 3))" && test "$now" -le "$((rtc + 3))" || exit 1
echo "OPENFLIP_NET_UTC_OK $now"

nic=
for entry in /sys/class/net/*; do
    case "$entry" in
        /sys/class/net/lo) continue ;;
        /sys/class/net/sit0)
            # CONFIG_IPV6_SIT creates an unused fallback tunnel.
            test "$(cat "$entry/type")" = 776
            test "$(cat "$entry/operstate")" = down
            continue ;;
    esac
    test -z "$nic"
    test "$(cat "$entry/address")" = "$mac"
    test "$(readlink -f "$entry/device/driver" | sed 's,.*/,,')" = virtio_net
    nic=${entry##*/}
done
test -n "$nic"
routes=$(ip -4 route show default)
test -z "$routes"
if test -f "/proc/sys/net/ipv6/conf/$nic/disable_ipv6"; then
    echo 1 > "/proc/sys/net/ipv6/conf/$nic/disable_ipv6"
fi
ip link set dev "$nic" up
ip -4 addr add "$addr/24" dev "$nic"
if ip -4 route get 203.0.113.1 >/dev/null 2>&1; then exit 1; fi

if test "$role" = client; then
    test ! -L /run/resolv.conf
    umask 022
    printf '%s\n' 'nameserver 192.0.2.2' 'options timeout:2 attempts:2' > /run/resolv.conf
fi
echo "OPENFLIP_NET_LINK_OK $role"
