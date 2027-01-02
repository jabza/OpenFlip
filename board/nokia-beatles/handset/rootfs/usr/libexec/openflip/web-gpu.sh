#!/bin/sh
# Lets the browser draw with the GPU, and ends that when it goes wrong twice. That
# holds for the installed system only, so an update tries again. Nothing here runs
# before somebody opens the browser. openflip-web-gpu.service calls the first four:
#   load     start the GPU's driver, unless this system has given up on it
#   check    as the web user: see whether the GPU draws right, once per system
#   ready    it does, so the browser may use it
#   ended    it doesn't, or the service stops
#   open     the browser starts, and
#   closed   has ended, with systemd's $SERVICE_RESULT and $EXIT_STATUS
# The state is one line: the system, a word and how often it went wrong.
#   trying   the driver starts for the first time. Found again later, the phone hung.
#   good     the GPU drew right
#   open     the browser is using it. Found at the next start, the phone hung or lost power.
#   bad      given up
set -eu
umask 022
state=${OPENFLIP_GPU_STATE:-/var/lib/openflip/gpu}
run=${OPENFLIP_GPU_RUN:-/run/openflip-gpu}
node=${OPENFLIP_GPU_NODE:-/dev/dri/renderD128}
release=${OPENFLIP_GPU_RELEASE:-/etc/os-release}
failed=3    # GPU_FAILED of native/web/render.h

system=$(sed -n 's/^BUILD_ID=//p' "$release")
build='' word=new fails=0
if [ -r "$state" ]; then read -r build word fails < "$state" || :; fi
if [ "$build" != "${system:=none}" ]; then word=new fails=0; fi

keep() {
    echo "$system $1 $fails" > "$state.new"
    mv "$state.new" "$state"
}

again() {   # it went wrong once more
    fails=$((fails + 1))
    if [ "$fails" -lt 2 ]; then keep good; return; fi
    give_up
}

give_up() {
    keep bad
    rm -f "$run/env"
    sync
    echo "web-gpu: the browser goes on without the GPU" >&2
}

case ${1:-} in
load)
    mkdir -p "${state%/*}" "$run"
    rm -f "$run/env"
    case $word in
        trying) give_up; exit 1 ;;
        open) again; if [ "$fails" -ge 2 ]; then exit 1; fi ;;
        bad) exit 1 ;;
        new) keep trying; sync ;;
    esac
    # Not every kernel has the driver. Nothing has gone wrong then.
    if ! modprobe msm || ! udevadm settle -t 3 || [ ! -e "$node" ]; then
        if [ "$word" = new ]; then rm -f "$state"; fi
        exit 1
    fi ;;
check)
    if [ "$word" = good ]; then exit 0; fi
    exec openflip-gpu ;;
ready)
    keep good
    echo "OPENFLIP_WEB_RENDER_NODE=$node" > "$run/env" ;;
ended)
    rm -f "$run/env"
    case ${SERVICE_RESULT:-success} in
        success|exec-condition) ;;
        *) give_up; modprobe -r msm || : ;;
    esac ;;
open)
    if [ -e "$run/env" ]; then keep open; fi ;;
closed)
    if [ "$word" != open ]; then exit 0; fi
    # Too much memory, or a stop that took too long, says nothing about the GPU.
    case ${SERVICE_RESULT:-success}:${EXIT_STATUS:-0} in
        *:$failed|watchdog:*|signal:*|core-dump:*) again ;;
        success:0) fails=0; keep good ;;
        *) keep good ;;
    esac ;;
*)
    echo "Usage: web-gpu.sh load | check | ready | ended | open | closed" >&2
    exit 2 ;;
esac
