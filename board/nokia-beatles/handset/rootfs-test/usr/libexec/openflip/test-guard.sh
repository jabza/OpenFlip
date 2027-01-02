#!/bin/sh
# Ends a RAM test: after ten minutes, or when the battery leaves 3.400 to
# 4.405 V three times in a row, or can't be measured for 90 seconds. The early
# start did the same while the system was sent. Ends in the phone's loader.
set -u
gauge=${OPENFLIP_GAUGE:-/sys/class/power_supply/pm8916-bms-vm/voltage_now}
# A shorter time is for QEMU. boot-ram.py refuses an image with either word.
limit=$(sed -n 's/.*openflip\.limit=\([0-9]*\).*/\1/p' /proc/cmdline)
limit=${limit:-600}
console=${OPENFLIP_CONSOLE:-/dev/ttyGS0}

now() { read -r up _ < /proc/uptime; echo "${up%.*}"; }
say() { echo "OPENFLIP_GUARD $*" > /dev/kmsg; timeout 1 sh -c "echo 'OPENFLIP_GUARD $*' > $console" 2>/dev/null; }
stop() {
    say "$*"
    systemctl --no-block reboot
    sleep 15
    reboot -f
}

watched=yes
if grep -qw 'openflip.gauge=none' /proc/cmdline; then watched=; fi
good=$(now)
bad=0
next=0
while :; do
    up=$(now)
    [ "$up" -lt "$limit" ] || stop "time $up s"
    uv=$(cat "$gauge" 2>/dev/null) || uv=
    case $uv in ''|*[!0-9]*) uv=0 ;; esac
    if [ "$uv" -ge 3400000 ] && [ "$uv" -le 4405000 ]; then
        good=$up
        bad=0
    elif [ "$uv" -gt 0 ]; then
        bad=$((bad + 1))
    fi
    if [ "$up" -ge "$next" ]; then
        say "$up s, $((uv / 1000)) mV"
        next=$((up + 20))
    fi
    if [ "$watched" ]; then
        [ $bad -lt 3 ] || stop "battery $((uv / 1000)) mV"
        [ $((up - good)) -le 90 ] || stop "battery unknown"
    fi
    sleep 2
done
