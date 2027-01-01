#!/usr/bin/env bash
# Use the same glibc and ARM compiler as the guest. Keep browser work opt-in.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
work=${WORK:-"$HOME/.cache/openflip"}
source "$root/scripts/web-paths.sh"
# ARM WebKit translation units can occupy several GiB apiece. Leave room
# for the kernel, cache and concurrent small builds. WEB_JOBS overrides this.
if [[ -z ${WEB_JOBS:-} ]]; then
    cores=$(nproc)
    budget=$(awk '/^MemTotal:/ {print int(($2 - 1048576) / 2359296)}' /proc/meminfo)
    (( budget > 0 )) || budget=1
    WEB_JOBS=$((cores < budget ? cores : budget))
fi
out=$JSC_OUT
sdk="$work/rootfs"
export PATH="$PATH:$sdk/host/bin" WK_USE_CCACHE=NO
if [[ -d $work/tools/usr/lib/ruby/3.3.0 ]]; then
    export RUBYLIB="$work/tools/usr/lib/ruby/3.3.0:$work/tools/usr/lib/$(gcc -dumpmachine)/ruby/3.3.0"
fi
flags="-mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -mthumb -g0"
case "${1:-}" in
    jsc)
        cmake -S "$src" -B "$out" -G Ninja \
            -DCMAKE_TOOLCHAIN_FILE="$sdk/host/share/buildroot/toolchainfile.cmake" \
            -DCMAKE_SYSTEM_NAME=Linux -DPORT=JSCOnly -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_C_FLAGS="$flags" -DCMAKE_CXX_FLAGS="$flags" -DCMAKE_ASM_FLAGS="$flags" \
            -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" -DCMAKE_C_FLAGS_RELEASE="-O2 -DNDEBUG" \
            -DENABLE_API_TESTS=OFF -DDEVELOPER_MODE=OFF -DOX62_NEVER_C_LOOP=ON \
            -DENABLE_JIT=ON -DENABLE_WEBASSEMBLY=ON -DENABLE_DFG_JIT=ON -DENABLE_FTL_JIT=OFF
        ninja -C "$out" -j"$WEB_JOBS" jsc
        ;;
    test)
        test -x "$out/bin/jsc"
        report="$out/openflip-engine.log"
        # A file on a Windows mount can have an inode too large for a 32-bit stat.
        fixture=$(mktemp "$work/engine.XXXXXXXX.js")
        trap 'rm -f -- "$fixture"' EXIT
        cp "$root/tests/web/engine.js" "$fixture"
        set -a
        source "$root/webkit/nokia-beatles.env"
        set +a
        timeout 180s qemu-arm -cpu cortex-a7 -L "$sdk/staging" \
            -E LD_LIBRARY_PATH="$out/lib:/usr/lib:/lib" \
            -E JSC_reportCompileTimes=1 -E JSC_dumpBBQDisassembly=1 -E JSC_useConcurrentJIT=false \
            "$out/bin/jsc" "$fixture" > "$report" 2>&1
        grep -F 'OPENFLIP_WEB_ENGINE_OK' "$report"
        for tier in 'using Baseline' 'using DFG' 'Generated BBQ'; do
            grep -qF "$tier" "$report" || { echo "No evidence of $tier in $report" >&2; exit 1; }
        done
        echo OPENFLIP_ARM_JIT_OK
        ;;
    compare)
        test -x "$out/bin/jsc"
        set -a
        source "$root/webkit/nokia-beatles.env"
        set +a
        python3 "$root/tests/web/compare-ox62.py" "$work" "$out"
        ;;
    wpe|wpe-configure)
        : "${WPE_TOOLCHAIN:?Set WPE_TOOLCHAIN to a CMake toolchain with WPE development dependencies}"
        build=$WPE_OUT
        # CMake's command-line flags replace these Buildroot SDK defaults on ARM.
        cflags="$flags -D_LARGEFILE_SOURCE -D_LARGEFILE64_SOURCE -D_FILE_OFFSET_BITS=64 -D_FORTIFY_SOURCE=1"
        cmake -S "$src" -B "$build" -G Ninja \
            -DCMAKE_TOOLCHAIN_FILE="$WPE_TOOLCHAIN" -DCMAKE_SYSTEM_NAME=Linux \
            -DCMAKE_C_FLAGS="$cflags" -DCMAKE_CXX_FLAGS="$cflags" -DCMAKE_ASM_FLAGS="$flags" \
            -DPORT=WPE -DCMAKE_BUILD_TYPE=MinSizeRel -C "$root/webkit/lean.cmake"
        cmake -DHEADER="$build/cmakeconfig.h" -P "$root/scripts/check-wpe-profile.cmake"
        if [[ $1 == wpe ]]; then
            cmake --build "$build" --parallel "$WEB_JOBS"
        fi
        ;;
    *) echo "Expected jsc, test, compare, wpe-configure, or wpe" >&2; exit 2 ;;
esac
