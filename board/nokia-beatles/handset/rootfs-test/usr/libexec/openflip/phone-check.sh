#!/bin/sh
# Tries the phone's parts without anybody's help, for the shell of a RAM test:
#
#   sh phone-check.sh           everything, about six minutes
#   sh phone-check.sh quick     without the sleep at the end, about four
#   sh phone-check.sh sleep     only that
#   sh phone-check.sh modem     the modem's processor and sound, about two minutes.
#                               Only with the owner's yes to exactly this, and in an
#                               image made with --modem. Nothing else starts it
#
# One line for each part: PASS, FAIL, or SKIP if there's nothing to try it with.
# Join a Wi-Fi network first. Lid open, browser closed. Names of networks and
# devices and numbers never show. It writes nothing but /run/phone-check.txt, and
# every switch goes back to where it was. For the sleep it leaves the cable, as
# the phone doesn't sleep while a computer is on it, and comes back by itself.
what=${1:-all}
out=/run/phone-check.txt
passed=0 failed=0 skipped=0
say() { echo "$*"; echo "$*" >> $out; }
pass() { passed=$((passed + 1)); say "PASS $*"; }
fail() { failed=$((failed + 1)); say "FAIL $*"; }
skip() { skipped=$((skipped + 1)); say "SKIP $*"; }
# judge RESULT NAME DETAIL
judge() { result=$1; shift; if [ "$result" = 0 ]; then pass "$@"; else fail "$@"; fi; }
up() { read -r t _ < /proc/uptime; echo "${t%.*}${t#*.}"; }     # hundredths of a second
since() { t=$(($(up) - $1)); echo "$((t / 100)).$((t / 10 % 10)) s"; }
D=openflip-device
state() { $D status 2>/dev/null | sed -n "s/^$1 //p"; }
# until SECONDS COMMAND...: waits for it to succeed
until_ok() {
    end=$(($(up) + $1 * 100)); shift
    until "$@" > /dev/null 2>&1; do [ "$(up)" -lt $end ] || return 1; sleep 0.3; done
}
is() { [ "$(state "$1")" = "$2" ]; }
# limit SECONDS COMMAND...: there's no timeout command here
limit() {
    seconds=$1; shift
    "$@" & job=$!
    (sleep "$seconds"; kill $job) > /dev/null 2>&1 & clock=$!
    wait $job; result=$?
    kill $clock 2> /dev/null
    return $result
}
bad='BUG:|Oops|WARNING:|Call [Tt]race|blocked for more|I/O error|hangcheck recover|under-?voltage|watchdog did not stop'

system_part() {
    until_ok 60 sh -c '[ "$(systemctl is-system-running)" != starting ]'
    [ -z "$(systemctl --failed --no-legend --plain)" ]; judge $? system "$(systemctl is-system-running), $(systemctl --failed --no-legend --plain | wc -l) failed units"
    systemctl is-active -q openflip-health.target; judge $? health "shell, phone and device service$([ "$(systemctl show -p NRestarts --value openflip)" = 0 ] || echo ', one crashed before')"
    sh /usr/libexec/openflip/test-locked.sh > /dev/null 2>&1
    case $? in 0) pass storage-lock "the phone's storage refuses writes" ;; *) skip storage-lock "no storage that refuses writes" ;; esac
    free=$(awk '/MemAvailable/ {print int($2 / 1024)}' /proc/meminfo)
    [ "$free" -ge 200 ]; judge $? memory "$free MB free, $(awk '/SwapTotal/ {print int($2 / 1024)}' /proc/meminfo) MB of room for packed pages"
    hot=$(cat /sys/class/thermal/thermal_zone*/temp 2> /dev/null | sort -n | tail -1)
    if [ -n "$hot" ]; then [ "$hot" -gt 5000 ] && [ "$hot" -lt 75000 ]; judge $? warmth "$((hot / 1000)) C at the warmest place of the chip"; else skip warmth "no sensor"; fi
    c=/sys/devices/system/cpu/cpu0/cpuidle
    if [ -d $c ]; then
        last=$(ls -d $c/state* | tail -1) before=$(cat "$last/time"); sleep 5
        part=$((($(cat "$last/time") - before) / 50000))
        [ $part -ge 50 ]; judge $? idle "a processor without work was off for $part % of five seconds"
    else skip idle "no idle states"; fi
}

battery_part() {
    mv=$(state battery_mv) t=$(state battery_deci_c)
    case $mv in ''|unknown) skip battery "no gauge"; return ;; esac
    [ "$mv" -ge 3400 ] && [ "$mv" -le 4405 ]; judge $? battery "$mv mV, $(state battery) %, charging $(state charging), full $(state full), cable $(state cable)"
    case $t in ''|unknown) fail battery-temperature "not known" ;; *) [ "$t" -ge 100 ] && [ "$t" -le 420 ]; judge $? battery-temperature "$((t / 10)).$((t % 10)) C" ;; esac
}

light() { cat /sys/class/leds/*"$1"*/brightness 2> /dev/null | head -1; }
lights_part() {
    for led in "torch torch" "keypad-light kbd_backlight"; do
        name=${led% *} file=${led#* } old=$(light "$file")
        [ -n "$old" ] || { skip "$name" "not there"; continue; }
        $D set "$name" on > /dev/null; sleep 0.3; on=$(light "$file")
        $D set "$name" off > /dev/null; sleep 0.3; off=$(light "$file")
        [ "$name" = keypad-light ] && $D set "$name" on > /dev/null
        # The keys have no light while the screen is dark.
        if [ "$name" = keypad-light ] && [ "$(cat /sys/class/backlight/*/bl_power | head -1)" != 0 ]; then skip "$name" "the screen is dark"; continue; fi
        [ "${on:-0}" -gt 0 ] && [ "$off" = 0 ]; judge $? "$name" "on $on, off $off"
    done
    old=$(state brightness)
    case $old in ''|unknown) skip brightness "no screen light" ;; *)
        $D set brightness 3 > /dev/null; sleep 0.3; low=$(cat /sys/class/backlight/*/brightness | head -1)
        $D set brightness 12 > /dev/null; sleep 0.3; high=$(cat /sys/class/backlight/*/brightness | head -1)
        $D set brightness "$old" > /dev/null
        [ "$low" -lt "$high" ]; judge $? brightness "$low, then $high" ;;
    esac
    if grep -qi vib /sys/class/input/event*/device/name 2> /dev/null; then
        faults() { journalctl -b -u openflip-device --no-pager -o cat 2> /dev/null | grep -c '^vibrator:'; }
        before=$(faults)
        $D vibrate 200 > /dev/null; sleep 0.5
        [ "$(faults)" = "$before" ]; judge $? vibrator "no fault in 0.2 s"
    else skip vibrator "not there"; fi
}

camera_part() {
    ls /dev/video* > /dev/null 2>&1 && grep -qi cam /sys/class/video4linux/*/name || { skip camera "not there"; return; }
    fps=$(limit 30 openflip-speed camera 2>&1 | grep -iE 'a second|fps' | head -1)
    [ -n "$fps" ]; judge $? camera "${fps:-no pictures}"
}

online() { is wifi online; }
network_part() {
    [ -e /sys/class/net/wlan0 ] || is wifi online || { skip wifi "off or not there. Join a network first"; return 1; }
    until_ok 30 online || { skip wifi "not online. Join a network first"; return 1; }
    for turn in 1 2; do
        $D set radio wifi off > /dev/null; until_ok 15 is wifi off || fail "wifi-off-$turn" "$(state wifi)"
        [ $turn = 1 ] && sleep 3
        from=$(up); $D set radio wifi on > /dev/null; until_ok 45 online; judge $? "wifi-again-$turn" "online after $(since "$from")"
    done
    router=$(ip route show default | sed -n 's/.*via \([0-9.]*\).*/\1/p' | head -1)
    answer=$(ping -c 10 "$router" 2> /dev/null | tail -2 | tr '\n' ' ')
    case $answer in *' 0% packet loss'*) pass router "$(echo "$answer" | sed 's/.*= *//')" ;; *) fail router "$(echo "$answer" | grep -o '[0-9]*% packet loss')" ;; esac
    from=$(up); limit 15 curl -fsS -o /dev/null https://example.com/ 2> /dev/null; result=$?
    judge $result https "name, certificate and page in $(since "$from"), curl says $result"
    speed=$(limit 40 curl -fsS -o /dev/null -m 35 -w '%{speed_download}' 'https://speed.cloudflare.com/__down?bytes=8000000' 2> /dev/null)
    speed=${speed%%.*}; [ "${speed:-0}" -gt 300000 ]; judge $? download "$((${speed:-0} / 1000)) kB a second"
    until_ok 20 test -e /run/systemd/timesync/synchronized; judge $? clock "set by the network, $(date -u +%Y-%m-%d)"
}

hotspot_part() {
    $D set radio hotspot on > /dev/null 2>&1 || { fail hotspot "refused"; return; }
    from=$(up); until_ok 40 is hotspot on; ok=$? took=$(since "$from")
    [ $ok = 0 ] && iw dev wlan0 info 2> /dev/null | grep -q 'type AP' && ip addr show dev wlan0 | grep -q 192.168.72. && nft list tables | grep -q hotspot
    judge $? hotspot "state $(state hotspot) after $took, $(iw dev wlan0 info 2> /dev/null | grep -o 'type .*\|channel [0-9]*' | tr '\n' ' ')"
    from=$(up); $D set radio hotspot off > /dev/null; until_ok 45 online; judge $? wifi-after-hotspot "online after $(since "$from")"
}

vpn_part() {
    # Keys of nobody, and a server that doesn't exist: the tunnel has to stay closed.
    key() { head -c 32 /dev/urandom | base64; }
    printf '[Interface]\nPrivateKey = %s\nAddress = 10.2.0.2/32\nDNS = 10.2.0.1\n[Peer]\nPublicKey = %s\nAllowedIPs = 0.0.0.0/0\nEndpoint = 192.0.2.1:51820\n' "$(key)" "$(key)" |
        $D vpn add phone-check > /dev/null || { fail vpn "the configuration was refused"; return; }
    $D vpn on phone-check > /dev/null
    until_ok 15 is vpn joining && grep -qs DEVTYPE=wireguard /sys/class/net/*/uevent; judge $? vpn "a tunnel, state $(state vpn)"
    if limit 8 curl -fsS -o /dev/null -m 6 https://1.1.1.1/ 2> /dev/null; then fail vpn-closed "traffic went around a tunnel without a server"; else pass vpn-closed "nothing goes around a tunnel without a server"; fi
    $D vpn off phone-check > /dev/null; $D vpn forget phone-check > /dev/null
    from=$(up); until_ok 30 limit 8 curl -fsS -o /dev/null -m 6 https://example.com/; judge $? vpn-off "online again after $(since "$from")"
}

bluetooth_part() {
    was=$(state bluetooth)
    case $was in ''|unknown) skip bluetooth "not there"; return ;; esac
    ls /sys/class/remoteproc/* > /dev/null 2>&1 || { skip bluetooth "no radio here"; return; }
    from=$(up); $D set radio bluetooth on > /dev/null; until_ok 40 is bluetooth on; judge $? bluetooth "$(state bluetooth) after $(since "$from")"
    if is bluetooth on; then
        $D bluetooth scan on > /dev/null; sleep 12; $D bluetooth scan off > /dev/null
        found=$($D bluetooth list | grep -c ':')
        if [ "$found" -gt 0 ]; then pass bluetooth-scan "$found devices in 12 s"; else skip bluetooth-scan "nobody answered in 12 s"; fi
        online; judge $? wifi-beside-bluetooth "wifi $(state wifi)"
    fi
    [ "$was" = off ] && $D set radio bluetooth off > /dev/null
}

# A program that dies has to come back by itself. That ends openflip-health.target,
# as an update isn't kept after a crash.
crash_part() {
    for unit in openflip-device openflip-phone openflip; do
        before=$(systemctl show -p NRestarts --value $unit)
        systemctl kill -s KILL $unit; from=$(up)
        until_ok 15 sh -c "[ \$(systemctl show -p NRestarts --value $unit) -gt ${before:-0} ] && systemctl is-active -q $unit"
        judge $? "crash-$unit" "back after $(since "$from")"
    done
    until_ok 10 sh -c "$D status | grep -q ^awake_for"; judge $? device-answers "after the crash"
}

# A tone of 1 kHz, 1.5 seconds, 12 dB below full. This awk has no sin(), so each
# sample comes from the two before it: 1.98.. is twice the cosine of 1/48 turn.
tone() {
    awk 'BEGIN { b = -0.130526192220; for (i = 0; i < 72000; i++) { v = int(8000 * a); if (v < 0) v += 65536
        printf "%02x%02x%02x%02x", v % 256, int(v / 256), v % 256, int(v / 256); n = 1.98288972274762 * a - b; b = a; a = n } }' | xxd -r -p
}
# How much of 1 kHz is in half a second of what the microphone heard, out of a
# thousandth of full, and how much there is of everything.
heard() {
    od -An -v -td2 -w2 | awk 'function root(x, r, i) { if (x <= 0) return 0; r = x > 1 ? x : 1; for (i = 0; i < 60; i++) r = (r + x / r) / 2; return r }
        NR > 38400 && n < 24000 { n++; d = $1 + 1.98288972274762 * b - c; c = b; b = d; q += $1 * $1; m += $1 }
        END { if (n < 24000) { print "0 0"; exit }
              printf "%d %d\n", 2 * root(b * b + c * c - 1.98288972274762 * b * c) / n / 32.768, root(q / n - m * m / n / n) / 32.768 }'
}
listen() {
    arecord -q -D default -t raw -f S16_LE -r 48000 -c 1 -d 2 /run/phone-check.raw 2> /dev/null & job=$!
    sleep 0.3
    [ "$1" = quiet ] || limit 5 aplay -q -D "$1" -t raw -f S16_LE -r 48000 -c 2 /run/phone-check.tone 2> /dev/null
    wait $job
    heard < /run/phone-check.raw; rm -f /run/phone-check.raw
}
partitions() {
    for name in modemst1 modemst2 fsg fsc; do
        for disk in /sys/class/block/mmcblk0p*; do
            grep -qx "PARTNAME=$name" "$disk/uevent" && sha256sum "/dev/${disk##*/}"
        done
    done
}
modem_part() {
    sh /usr/libexec/openflip/test-locked.sh > /dev/null 2>&1 && systemctl cat openflip-rmtfs | grep -q '^ExecStart=.*rmtfs .*-r ' ||
        { fail modem "the phone's storage isn't locked, so it stays off"; return; }
    grep -qw openflip.modem=0 /proc/cmdline && { skip modem "this image can't start it"; return; }
    before=$(partitions)
    [ "$(echo "$before" | grep -c .)" -ge 3 ]; judge $? modem-partitions "$(echo "$before" | grep -c .) found"
    for turn in 1 2 3; do
        from=$(up); systemctl start openflip-modem; result=$?; took=$(since "$from")
        mode=$(qmicli -d qrtr://0 --dms-get-operating-mode 2> /dev/null | sed -n "s/.*Mode: '\(.*\)'/\1/p")
        [ "$mode" = low-power ] || result=1
        judge $result "modem-start-$turn" "$took, transmitter: ${mode:-no answer}"
        if [ $result != 0 ]; then systemctl stop openflip-modem; return; fi
        [ $turn = 3 ] && break
        from=$(up); systemctl stop openflip-modem; judge $? "modem-stop-$turn" "$(since "$from")"
        sleep 2
    done
    until_ok 30 grep -q msm8916 /proc/asound/cards; judge $? sound-card "$(grep -c '\[' /proc/asound/cards) found"
    until_ok 10 is route speaker; judge $? route "$(state route), headset $(state headset)"
    tone > /run/phone-check.tone
    set -- $(listen quiet); quiet=${1:-0}; say "     the room: $quiet of 1 kHz, ${2:-0} in all, out of 1000"
    for to in default ring earpiece; do
        way=$to; [ $to = earpiece ] && { way=default; $D route earpiece > /dev/null; sleep 0.5; }
        set -- $(listen $way)
        [ "${1:-0}" -ge $((quiet * 5 + 2)) ]; judge $? "sound-$to" "the microphone heard ${1:-0} of 1 kHz, ${2:-0} in all"
    done
    $D route off > /dev/null; rm -f /run/phone-check.tone
    systemctl stop openflip-modem
    [ "$(partitions)" = "$before" ]; judge $? calibration "the modem's partitions are as before"
}

sleeps() { journalctl -b -u openflip-device --no-pager -o cat 2> /dev/null | grep '^slept'; }
# Three alarms, each from a program of its own, and the phone has to sleep up to each.
sleep_part() {
    usb=/sys/kernel/config/usb_gadget/openflip/UDC udc=$(cat /sys/kernel/config/usb_gadget/openflip/UDC 2> /dev/null)
    # If the shell holds on to the screen for longer, this waits with it.
    until_ok 90 sh -c "! $D status | grep -qE '^awake_for (held: screen|screen)\$'" || { fail sleep "the screen stays on: $(state awake_for)"; return; }
    [ -n "$udc" ] && echo '' > $usb
    until_ok 125 sh -c "$D status | grep -q '^awake_for -\$'" || { [ -n "$udc" ] && echo "$udc" > $usb; fail sleep "awake for: $(state awake_for)"; return; }
    before=$(sleeps | wc -l); from=$(date +%s)
    for after in 25 50 75 110; do $D wake-at +$after > /dev/null; done
    while [ $(($(date +%s) - from)) -lt 78 ]; do sleep 0.5; done
    $D inhibit phone-check > /dev/null 2>&1 & hold=$!
    [ -n "$udc" ] && echo "$udc" > $usb
    sleep 3
    sleeps | tail -n +$((before + 1)) > /run/phone-check.sleeps
    total=$(awk '{s += $2} END {print s + 0}' /run/phone-check.sleeps) times=$(wc -l < /run/phone-check.sleeps)
    others=$(grep -ciE 'keypad|gpio-keys|pwrkey|unknown' /run/phone-check.sleeps)
    while read -r line; do say "     $line"; done < /run/phone-check.sleeps
    [ "$total" -ge 50 ]; judge $? sleep "$total of 75 seconds, in $times times"
    [ "$others" = 0 ]; judge $? woken-by-alarm "$others times by a key or something unknown"
    kill $hold 2> /dev/null
}

log_part() {
    n=$(dmesg | grep -cE "$bad"); [ "$n" = 0 ]; judge $? kernel-log "$n lines that shouldn't be there"
    dmesg | grep -E "$bad" | tail -5 | cut -c1-160 | while read -r line; do say "     $line"; done
    left=$(systemctl --failed --no-legend --plain | wc -l); [ "$left" = 0 ]; judge $? at-the-end "$left failed units"
}
finish() { log_part; say "PHONE_CHECK_DONE $passed passed, $failed failed, $skipped skipped"; }

if [ "$what" != asleep ]; then : > $out; fi
if [ "$what" = modem ]; then modem_part; finish; exit; fi
if [ "$what" = all ] || [ "$what" = quick ]; then
    system_part; battery_part; lights_part; camera_part
    if network_part; then hotspot_part; vpn_part; fi
    bluetooth_part; crash_part
fi
if [ "$what" = quick ]; then finish; exit; fi
if [ "$what" != asleep ]; then
    # This shell ends with the cable, so the rest runs on its own.
    echo "Now the sleep. The cable goes quiet for up to four minutes. Then: cat $out"
    systemd-run -q --collect --unit=phone-check --setenv=PASSED=$passed --setenv=FAILED=$failed --setenv=SKIPPED=$skipped \
        /bin/sh "$(readlink -f "$0")" asleep
    exit
fi
passed=${PASSED:-0} failed=${FAILED:-0} skipped=${SKIPPED:-0}
sleep_part
finish
echo "$(tail -1 $out)" > /dev/kmsg
