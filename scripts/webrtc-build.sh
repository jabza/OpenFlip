#!/usr/bin/env bash
# Build WebRTC for the phone, which carries the calls of both networks. It's Signal's
# version, with the engines of both in it: RingRTC's half in C++, and Telegram's tgcalls.
# It brings its own compiler. Its source takes 9 GB, so what comes out is worth keeping:
# nothing is done where WORK/webrtc/CPU has the library of this state already.
# Fetching is an explicit setup step. Everything else runs offline.
set -euo pipefail
if [[ $# -lt 1 || $# -gt 2 ]]; then
    echo 'Usage: bash scripts/webrtc-build.sh WORK --fetch | WORK [arm|x64]' >&2
    exit 2
fi
here=$(dirname "$(dirname "$(realpath -e "$0")")")
ours=$here/native/talk/calls/telegram
work=$(realpath -e "$1")
cpu=${2:-arm}
webrtc=9e10ebaa0fa650ec960c64590735c258197a973a  # 8127b, which RingRTC v2.79.0 asks for
tgcalls=158c681c951da537e5cfe482a247e4a239fb9026 # They have no versions.
depot=5155865cca5e79641f6f1c731279a428e2aa1b63   # Google's tools to fetch it with
at=$work/webrtc-source
state=$(cat "$0" "$ours"/* | sha256sum | cut -d' ' -f1)
if [[ $cpu == --fetch ]]; then
    if [[ $(cat "$work/webrtc/arm/state" 2> /dev/null) == "$state" ]]; then echo OPENFLIP_WEBRTC_SOURCE_OK; exit 0; fi
    commit_of()
    {
        [[ $(git -C "$1" rev-parse HEAD 2> /dev/null) == "$3" ]] && return
        rm -rf "$1"
        git init --quiet "$1"
        git -C "$1" fetch --quiet --depth 1 "$2" "$3"
        git -C "$1" checkout --quiet --detach FETCH_HEAD
    }
    mkdir -p "$at"
    bash "$here/scripts/talk-build.sh" --source
    commit_of "$at/depot_tools" https://chromium.googlesource.com/chromium/tools/depot_tools.git "$depot"
    commit_of "$at/tgcalls" https://github.com/TelegramMessenger/tgcalls "$tgcalls"
    export PATH=$at/depot_tools:$PATH DEPOT_TOOLS_UPDATE=0 DEPOT_TOOLS_METRICS=0
    "$at/depot_tools/ensure_bootstrap" > "$at/fetch.log"
    # What only tests, Android or a browser would need stays away.
    cat > "$at/.gclient" << 'EOF'
solutions = [{
    "name": "src", "url": "https://github.com/signalapp/webrtc.git", "deps_file": "DEPS",
    "custom_deps": {"src/third_party/androidx": None, "src/third_party/android_deps": None, "src/third_party/instrumented_libs": None},
}]
target_os = ["linux"]
target_cpu = ["arm", "x64"]
EOF
    [[ -d $at/src/.git ]] && git -C "$at/src" checkout --quiet --force
    (cd "$at" && gclient sync --nohooks --no-history --force --revision "src@$webrtc" >> "$at/fetch.log")
    cd "$at/src"
    python3 tools/clang/scripts/update.py >> "$at/fetch.log"
    for a in arm amd64; do python3 build/linux/sysroot_scripts/install-sysroot.py --arch="$a" >> "$at/fetch.log"; done
    python3 build/util/lastchange.py -o build/util/LASTCHANGE
    git apply "$ours/webrtc.patch"
    ln -sfn ../tgcalls tgcalls
    echo OPENFLIP_WEBRTC_SOURCE_OK
    exit 0
fi
to=$work/webrtc/$cpu
if [[ $(cat "$to/state" 2> /dev/null) == "$state" ]]; then echo "OPENFLIP_WEBRTC_BUILD_OK $cpu, from before"; exit 0; fi
cd "$at/src"
mkdir -p "$to" openflip "out/$cpu"
cp -u "$ours"/{BUILD.gn,engine.cc} openflip/
# Both halves of RingRTC have to agree on what they say to each other.
ln -sfn "$here/native/talk/calls/ringrtc/src/rust/src/webrtc_include" ringrtc/rffi/api
cat > "out/$cpu/args.gn" << EOF
target_cpu = "$cpu"
is_debug = false
symbol_level = 0
treat_warnings_as_errors = false
use_siso = false
rtc_build_examples = false
rtc_build_tools = false
rtc_include_tests = false
rtc_enable_protobuf = false
rtc_disable_metrics = true
rtc_disable_trace_events = true
rtc_enable_sctp = true
rtc_build_dcsctp = true
rtc_libvpx_build_vp9 = true
enable_libaom = false
rtc_include_ilbc = false
rtc_opus_support_dred = false
rtc_video_psnr = false
rtc_include_pulse_audio = false
rtc_use_pipewire = false
rtc_use_x11 = false
use_glib = false
EOF
export PATH=$at/depot_tools:$PATH DEPOT_TOOLS_UPDATE=0
buildtools/linux64/gn gen "out/$cpu" > "$at/$cpu.log"
third_party/ninja/ninja -C "out/$cpu" -j"${JOBS:-$(nproc)}" webrtc >> "$at/$cpu.log" || { grep -E 'error:|^FAILED' -A5 "$at/$cpu.log" | head -40 >&2; exit 1; }
cp "out/$cpu/obj/libwebrtc.a" "$to/"
cp LICENSE "$to/LICENSE.webrtc"
# Whoever gets the phone's image may have this source too. See scripts/release-sources.sh.
git -C "$at/tgcalls" archive --prefix="tgcalls-$tgcalls/" HEAD | gzip -n > "$to/tgcalls.tar.gz"
echo "$state" > "$to/state"
echo "OPENFLIP_WEBRTC_BUILD_OK $cpu $(stat -c %s "$to/libwebrtc.a")"
