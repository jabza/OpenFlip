#!/bin/sh
# How much does the phone use asleep? For the shell of a RAM test, Wi-Fi joined, browser
# closed, battery 85 percent or more:
#
#   sh battery-test.sh          with the cable in, by itself. The charger stays off meanwhile
#   sh battery-test.sh pull     then pull the cable and close the phone within ten minutes
#
# It runs on without the shell: 40 minutes to settle, 60 minutes asleep with Wi-Fi, 50
# minutes asleep without. Every ten minutes it wakes for a few seconds and measures. After
# that, with the cable in: cat /run/battery-test.txt
#
# The ten minutes of a RAM test become four hours. The battery's limits stay as they are,
# 3.400 to 4.405 V. Nothing is written to the phone. What it finds also goes into the
# kernel's log, which outlives a restart into the loader: fastboot oem ramoops console
T=${BATTERY_TEST_MINUTE:-60}        # a minute. Shorter to try this file on a computer
out=${BATTERY_TEST_OUT:-/run/battery-test.txt}
B=${BATTERY_TEST_GAUGE:-/sys/class/power_supply/pm8916-bms-vm}
C=/sys/class/power_supply/pm8916-lbc-chgr/charge_behaviour
U=/sys/kernel/config/usb_gadget/openflip/UDC
D=openflip-device
say() { echo "$*" >> $out; echo "BATTERY_TEST $*" > /dev/kmsg; }
state() { $D status 2> /dev/null | sed -n "s/^$1 //p"; }
up() { read -r t _ < /proc/uptime; echo "${t%.*}"; }
number() { cat "$1" 2> /dev/null || echo 0; }

if [ "$1" != run ]; then
    [ "$(state wifi)" = online ] || { echo "Join a Wi-Fi network first"; exit 1; }
    [ "$(state battery)" -ge 85 ] || { echo "The battery is at $(state battery) percent. Charge it first"; exit 1; }
    touch /run/openflip-long-test
    : > $out
    systemd-run -q --collect --unit=battery-test /bin/sh "$(readlink -f "$0")" run "$1"
    if [ "$1" = pull ]; then echo "BATTERY_TEST_READY Pull the cable and close the phone. Plug it in again after two and a half hours."
    else echo "BATTERY_TEST_READY The cable goes quiet now and comes back in two and a half hours."; fi
    exit
fi

# Resting voltage to hundredths of a percent, by the table in the board description.
percent() {
    awk -v v="$1" 'BEGIN { n = split("4380 100 4292 95 4234 90 4190 85 4158 80 4125 75 4090 70 4040 65 3988 60 3950 55 3925 50 3880 45 3840 40 3800 35 3784 30 3761 25 3743 20 3722 16 3702 13 3690 11", a, " ")
        for (i = 3; i < n; i += 2) if (v >= a[i] || i == n - 1) { printf "%d", 100 * (a[i + 1] + (v - a[i]) * (a[i - 1] - a[i + 1]) / (a[i - 2] - a[i])); exit } }'
}
slept() { journalctl -b -u openflip-device --no-pager -o cat 2> /dev/null | grep '^slept'; }
# One line of readings. Keeps rest for the sums.
measure() {
    $D inhibit battery-test > /dev/null 2>&1 & hold=$!
    sleep 3
    sum=0; for i in 1 2 3 4 5; do sum=$((sum + $(number $B/voltage_now) / 1000)); sleep 0.5; done
    rest=$(($(number $B/voltage_ocv) / 1000)) awake=$((sum / 5)) at=$(up) lines=$(slept | wc -l)
    say "$1 at $at s: rest $rest mV, awake $awake mV, gauge $(number $B/capacity) %, $(state battery_deci_c) tenths C, wifi $(state wifi), cable $(state cable), slept $(slept | awk '{s += $2} END {print s + 0}') s in $lines times"
    kill $hold 2> /dev/null
}
# phase NAME MINUTES: asleep but for a look every ten minutes, then what it took.
phase() {
    measure "$1 begins"; from=$at v0=$rest a0=$awake l0=$lines
    end=$((from + $2 * T)) next=$((from + 10 * T))
    while :; do
        [ $next -le $end ] || next=$end
        in=$((next - $(up) + 1)); [ $in -gt 1 ] || in=1
        $D wake-at +$in > /dev/null
        while [ "$(up)" -lt $next ]; do sleep 2; done
        [ $next -ge $end ] && break
        measure "$1"; next=$((next + 10 * T))
    done
    measure "$1 ends"
    say "$1 $(awk -v a="$(percent $v0)" -v b="$(percent $rest)" -v c="$(percent $a0)" -v d="$(percent $awake)" -v s=$((at - from)) \
        'BEGIN { printf "RESULT in %d min: by the resting voltage %.2f %% an hour, %.0f mA; by the voltage awake %.2f %% an hour, %.0f mA", s / 60, (a - b) * 36 / s, (a - b) * 540 / s, (c - d) * 36 / s, (c - d) * 540 / s }')"
    slept | tail -n +$((l0 + 1)) | sed 's/^slept \([0-9]*\) s, woken by //; s/,.*//' | sort | uniq -c | sort -rn | head -8 | while read -r line; do say "$1 woken by: $line"; done
}

if [ "$2" = pull ]; then
    end=$(($(up) + 10 * T))
    until [ "$(state cable)" = 0 ]; do [ "$(up)" -lt $end ] || { say "the cable stayed in, nothing was measured"; rm -f /run/openflip-long-test; exit; }; sleep 1; done
else
    sleep 2; udc=$(cat $U)
    echo force-discharge > $C || { say "this kernel can't leave the charger off"; rm -f /run/openflip-long-test; exit; }
    echo '' > $U        # or a computer keeps the phone awake
fi
say "begins. Charger: $(cat $C 2> /dev/null), $(number /sys/power/suspend_stats/success) sleeps so far"
phase settling ${BATTERY_TEST_FIRST:-40}
phase with-wifi 60
$D set radio wifi off > /dev/null; sleep 5
phase without-wifi 50
$D set radio wifi on > /dev/null
[ "$2" = pull ] || { echo auto > $C; echo "$udc" > $U; }
say "$(grep . /sys/power/suspend_stats/success /sys/power/suspend_stats/fail /sys/power/suspend_stats/last_failed_dev 2> /dev/null | sed 's/.*stats.//' | tr '\n' ' ')"
say "idle states asleep: $(cat /sys/devices/system/cpu/cpu*/cpuidle/state*/s2idle/time 2> /dev/null | tr '\n' ' ') us"
say "BATTERY_TEST_DONE"
