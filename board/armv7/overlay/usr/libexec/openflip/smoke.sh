#!/bin/sh
set -eu
cat /run/openflip/hardware
grep -qx 'profile=qemu-virt' /run/openflip/hardware
test "$(cat /proc/1/comm)" = systemd
test "$(uname -m)" = armv7l
test "$(grep -c '^processor' /proc/cpuinfo)" -eq 2
test -S /run/dbus/system_bus_socket
busctl --system --timeout=5s call org.freedesktop.DBus /org/freedesktop/DBus org.freedesktop.DBus ListNames |
    grep -q '"org.freedesktop.systemd1"'
echo "D-Bus reports systemd on the system bus"
test -c /dev/ttyAMA0
test -r /sys/fs/cgroup/cgroup.controllers
grep -qw memory /sys/fs/cgroup/cgroup.controllers
if grep -qw 'openflip[.]readonly=1' /proc/cmdline; then
    grep -q ' / squashfs ro,' /proc/mounts
    grep -q ' /var tmpfs rw,' /proc/mounts
    test "$(cat /sys/block/vda/ro)" = 1
    echo "OPENFLIP_READONLY_OK"
fi
openflip-shell --self-test
echo "OpenFlip guest $(uname -r) $(uname -m)"
grep -E '^(MemTotal|MemAvailable):' /proc/meminfo
echo "OPENFLIP_SMOKE_OK"
systemctl --no-block poweroff
