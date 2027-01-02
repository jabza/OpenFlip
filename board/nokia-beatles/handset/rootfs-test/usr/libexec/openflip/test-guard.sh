#!/bin/sh
# Ends a RAM test: after ten minutes, or when the battery leaves 3.400 to
# 4.405 V three times in a row, or can't be measured for 90 seconds. Only
# battery-test.sh makes four hours of the ten minutes. Time asleep
# counts for the first and not for the last: the battery can only be measured
# again a second after the phone woke up. The early start did the same while the
# system was sent. Ends in the phone's loader.
set -u
gauge=${OPENFLIP_GAUGE:-/sys/class/power_supply/pm8916-bms-vm/voltage_now}
# A shorter time is for QEMU. boot-ram.py refuses an image with either word.
limit=$(sed -n 's/.*openflip\.limit=\([0-9]*\).*/\1/p' /proc/cmdline)
limit=${limit:-600}
console=${OPENFLIP_CONSOLE:-/dev/ttyGS0}
uptime=${OPENFLIP_UPTIME:-/proc/uptime}
long=${OPENFLIP_LONG:-/run/openflip-long-test}
charger=${OPENFLIP_CHARGER:-/sys/class/power_supply/pm8916-lbc-chgr/charge_behaviour}

now() { read -r up _ < "$uptime"; echo "${up%.*}"; }
# Writing to the cable can wait forever for a computer that doesn't read.
writer=
say() {
    echo "OPENFLIP_GUARD $*" > /dev/kmsg
    [ -z "$writer" ] || kill "$writer" 2>/dev/null
    echo "OPENFLIP_GUARD $*" 2>/dev/null > "$console" & writer=$!
}
stop() {
    say "$*"
    # battery-test.sh switches the charger off, and the loader wouldn't switch it on.
    [ ! -e "$charger" ] || echo auto > "$charger"
    systemctl --no-block reboot
    sleep 15
    reboot -f
}

watched=yes
if grep -qw 'openflip.gauge=none' /proc/cmdline; then watched=; fi
unknown=0
bad=0
next=0
while :; do
    up=$(now)
    [ ! -e "$long" ] || limit=14400
    [ "$up" -lt "$limit" ] || stop "time $up s"
    uv=$(cat "$gauge" 2>/dev/null) || uv=
    case $uv in ''|*[!0-9]*) uv=0 ;; esac
    if [ "$uv" -ge 3400000 ] && [ "$uv" -le 4405000 ]; then
        unknown=0
        bad=0
    elif [ "$uv" -gt 0 ]; then
        bad=$((bad + 1))
    fi
    unknown=$((unknown + 1))    # looks since a good one, this one too
    if [ "$up" -ge "$next" ]; then
        say "$up s, $((uv / 1000)) mV"
        next=$((up + 20))
    fi
    if [ "$watched" ]; then
        [ $bad -lt 3 ] || stop "battery $((uv / 1000)) mV"
        [ $unknown -le 45 ] || stop "battery unknown"
    fi
    sleep 2
done
