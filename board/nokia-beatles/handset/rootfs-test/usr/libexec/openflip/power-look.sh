#!/bin/sh
# What uses power while nothing happens? About two minutes in the shell of a RAM test. First
# with the screen on, then dark. Names of programs and parts only.
#   sh power-look.sh [screen]      screen: wait for the screen to go dark by itself in between
out=/run/power-look.txt; : > $out
say() { echo "$*" >> $out; }
programs() { for p in /proc/[0-9]*; do awk -v p="${p#/proc/}" '{n = $0; sub(/^[0-9]+ \(/, "", n); sub(/\) .*/, "", n); r = $0; sub(/^.*\) /, "", r); split(r, a, " "); print p, a[12] + a[13], n}' $p/stat 2>/dev/null; done; }
look() {
    say "== $1"
    openflip-device status | grep -E '^(awake_for|wifi |bluetooth |cable|screen|charging|battery_mv)' | grep -v _name | tr '\n' ';' >> $out; say ""
    cat /proc/interrupts > /run/pl.i0; programs > /run/pl.p0; up0=$(cut -d' ' -f1 /proc/uptime)
    for c in 0 1; do for s in /sys/devices/system/cpu/cpu$c/cpuidle/state*; do echo "$c ${s##*/} $(cat $s/name) $(cat $s/time) $(cat $s/usage)"; done; done > /run/pl.c0
    cat /sys/devices/system/cpu/cpufreq/policy0/stats/time_in_state > /run/pl.f0 2>/dev/null
    sleep 20
    cat /proc/interrupts > /run/pl.i1; programs > /run/pl.p1
    for c in 0 1; do for s in /sys/devices/system/cpu/cpu$c/cpuidle/state*; do echo "$c ${s##*/} $(cat $s/name) $(cat $s/time) $(cat $s/usage)"; done; done > /run/pl.c1
    cat /sys/devices/system/cpu/cpufreq/policy0/stats/time_in_state > /run/pl.f1 2>/dev/null
    say "idle, percent of the time and times a second:"
    awk 'NR == FNR {t[$1 $2] = $4; u[$1 $2] = $5; next} {printf "  cpu%s %s %.1f%% %.0f/s\n", $1, $3, ($4 - t[$1 $2]) / 200000, ($5 - u[$1 $2]) / 20}' /run/pl.c0 /run/pl.c1 >> $out
    say "clock, percent of the time:"
    awk 'NR == FNR {t[$1] = $2; next} $2 > t[$1] {printf "  %d MHz %.0f%%;", $1 / 1000, ($2 - t[$1]) / 20}' /run/pl.f0 /run/pl.f1 >> $out; say ""
    say "interrupts a second:"
    awk 'NR == FNR {t[$1] = $2 + $3; next} {d = ($2 + $3 - t[$1]) / 20; if (d >= 0.5) {n = $1; for (i = 4; i <= NF; i++) n = n " " $i; printf "%8.1f %s\n", d, n}}' /run/pl.i0 /run/pl.i1 | sort -rn | head -14 >> $out
    say "programs, thousandths of one processor:"
    awk 'NR == FNR {t[$1] = $2; next} ($1 in t) && $2 > t[$1] {printf "%8.1f %s\n", ($2 - t[$1]) / 2, $3 " " $4}' /run/pl.p0 /run/pl.p1 | sort -rn | head -14 >> $out
    say "supplies that are on: name, users, uV, mode"
    for r in /sys/class/regulator/regulator.*; do [ "$(cat $r/state 2>/dev/null)" = enabled ] && echo "  $(cat $r/name) $(cat $r/num_users) $(cat $r/microvolts 2>/dev/null) $(cat $r/opmode 2>/dev/null)"; done >> $out
    say "parts awake by their own account:"
    for d in /sys/bus/*/devices/*; do [ "$(cat $d/power/runtime_status 2>/dev/null)" = active ] && echo "${d##*/} ($(cat $d/power/control), $(cat $d/power/runtime_usage 2>/dev/null))"; done | sort -u | tr '\n' ';' >> $out; say ""
}
openflip-device inhibit power-look > /dev/null 2>&1 & hold=$!
look "screen on"
if [ "$1" = screen ]; then end=90; while [ $end -gt 0 ] && [ "$(cat /sys/class/backlight/*/bl_power | head -1)" = 0 ]; do sleep 1; end=$((end - 1)); done; sleep 12; look "screen dark"; fi
kill $hold 2>/dev/null
say "== wakeup sources that stirred: name, times, kept awake ms"
for w in /sys/class/wakeup/*; do n=$(cat $w/active_count); [ "$n" -gt 0 ] && echo "  $(cat $w/name) $n $(cat $w/total_time_ms)"; done >> $out
say "== sleep"; grep . /sys/power/suspend_stats/* 2>/dev/null | sed 's/.*stats.//' | tr '\n' ';' >> $out; say ""
journalctl -b -u openflip-device --no-pager -o cat | grep '^slept' | tail -20 >> $out
cat $out
