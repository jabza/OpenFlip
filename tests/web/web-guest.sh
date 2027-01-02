#!/bin/sh
# Runs only in a disposable ARM Linux guest. Do not enable on a phone.
set -eu
grep -aq 'linux,dummy-virt' /proc/device-tree/compatible
test "$(uname -m)" = armv7l
test "$(grep -c '^processor' /proc/cpuinfo)" -eq 2
test "$(id -u)" = 988
test "$(cat /proc/1/comm)" = systemd
grep -q ' / squashfs ro,' /proc/mounts
test "$(cat /sys/block/vda/ro)" = 1
grep -q '^CapEff:[[:space:]]*0*$' /proc/self/status
grep -q '^NoNewPrivs:[[:space:]]*1$' /proc/self/status
test -w "$XDG_RUNTIME_DIR"
echo "OPENFLIP_WEB_GUEST_OK $(uname -r)"
grep -q '^some avg10=' /proc/pressure/memory
grep -q '^full avg10=' /proc/pressure/memory
echo OPENFLIP_WEB_PSI_OK
openflip-bwrap-test
dbus-run-session -- /bin/sh /usr/libexec/openflip/private-bus.sh
openflip-web-frame-test
openflip-web-data-test
openflip-web-profile-test
case "$1" in
    helpers) ;;
    offline) openflip-web-smoke ;;
    playback) openflip-web-media ;;
    *) exit 2 ;;
esac
echo OPENFLIP_WEB_TEST_OK
