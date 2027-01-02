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
web_sdk="$work/wpe-sdk"
playback=${WPE_PLAYBACK:-0}
[[ $playback == 0 || $playback == 1 ]] || { echo "Invalid WPE_PLAYBACK" >&2; exit 2; }
if [[ $playback == 1 ]]; then
    # Never reconfigure the lean SDK or its in-progress Ninja tree in place.
    web_sdk="$work/wpe-sdk-playback"
    WPE_TOOLCHAIN="$web_sdk/host/share/buildroot/toolchainfile.cmake"
    WPE_OUT="$work/build/wpe-playback-$revision"
fi
if [[ ${1:-} == wpe || ${1:-} == wpe-configure ]] &&
   [[ ${WPE_TOOLCHAIN:-} == "$web_sdk/host/share/buildroot/toolchainfile.cmake" ]]; then
    sdk="$web_sdk"
    # Use this SDK's target-aware pkg-config, code generators and matching Ruby.
    export PATH="$sdk/host/bin:$PATH"
    unset RUBYLIB PKG_CONFIG_PATH PKG_CONFIG_LIBDIR PKG_CONFIG_SYSROOT_DIR
else
    export PATH="$PATH:$sdk/host/bin"
fi
# WebKit generators import Python helpers from the pinned source. Keep the
# checkout byte-clean so a second build can verify it without a fresh clone.
export WK_USE_CCACHE=NO PYTHONDONTWRITEBYTECODE=1
if [[ $sdk == "$work/rootfs" && -d $work/tools/usr/lib/ruby/3.3.0 ]]; then
    export RUBYLIB="$work/tools/usr/lib/ruby/3.3.0:$work/tools/usr/lib/$(gcc -dumpmachine)/ruby/3.3.0"
fi
profiles=(-C "$src/arm32/profiles/msm8905.cmake" -C "$root/webkit/lean.cmake")
case "${1:-}" in
    jsc)
        cmake -S "$src" -B "$out" -G Ninja \
            -DCMAKE_TOOLCHAIN_FILE="$sdk/host/share/buildroot/toolchainfile.cmake" \
            -DCMAKE_SYSTEM_NAME=Linux -DPORT=JSCOnly -DCMAKE_BUILD_TYPE=Release \
            "${profiles[@]}" \
            -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" -DCMAKE_C_FLAGS_RELEASE="-O2 -DNDEBUG" \
            -DENABLE_API_TESTS=OFF -DDEVELOPER_MODE=OFF -DENABLE_FTL_JIT=OFF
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
        source "$profile"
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
        source "$profile"
        set +a
        python3 "$root/tests/web/compare-arm32.py" "$work" "$out" "$src/arm32/test"
        ;;
    wpe|wpe-configure)
        : "${WPE_TOOLCHAIN:?Set WPE_TOOLCHAIN to a CMake toolchain with WPE development dependencies}"
        build=$WPE_OUT
        if [[ $playback == 1 ]]; then
            profiles+=(-C "$root/webkit/playback.cmake")
        fi
        # Speed rather than size, and clang: webkit/README.md says what it brings.
        # WPE_COMPILER=gcc builds as before, with the SDK's own compiler.
        case ${WPE_COMPILER:=clang} in
            gcc) compiler=(-DCMAKE_TOOLCHAIN_FILE="$WPE_TOOLCHAIN") ;;
            clang)
                [[ $WPE_TOOLCHAIN == */host/share/buildroot/toolchainfile.cmake ]] ||
                    { echo 'clang needs the toolchain file of a Buildroot SDK' >&2; exit 2; }
                compiler=(-DCMAKE_TOOLCHAIN_FILE="$src/arm32/profiles/buildroot-clang.cmake"
                          -DBUILDROOT_SDK="${WPE_TOOLCHAIN%/host/share/buildroot/toolchainfile.cmake}")
                # What real pages use is built for speed, the rest for size.
                profiles+=(-C "$src/arm32/profiles/browsing.cmake") ;;
            *) echo 'WPE_COMPILER is clang or gcc' >&2; exit 2 ;;
        esac
        # CMake would silently start over with half of the old options.
        if [[ -f $build/CMakeCache.txt ]] &&
           ! grep -q "^CMAKE_TOOLCHAIN_FILE:[A-Z]*=${compiler[0]#*=}$" "$build/CMakeCache.txt"; then
            echo "Built with another compiler: $build. Rename or remove that folder first." >&2
            exit 2
        fi
        cmake -S "$src" -B "$build" -G Ninja "${compiler[@]}" -DCMAKE_SYSTEM_NAME=Linux \
            -DPORT=WPE -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_BUILD_TYPE=Release "${profiles[@]}" \
            -DCMAKE_C_FLAGS_RELEASE="-O2 -DNDEBUG" -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG"
        cmake -DHEADER="$build/cmakeconfig.h" -DPLAYBACK="$playback" -P "$root/scripts/check-wpe-profile.cmake"
        # Both standalone hosts and the keypad test include wpe-platform.h.
        # Generate its enum header even for configure-only developer builds.
        ninja -C "$build" DerivedSources/WPEPlatform/wpe/WPEEnumTypes.h
        if [[ $1 == wpe ]]; then
            cmake --build "$build" --parallel "$WEB_JOBS"
        fi
        ;;
    *) echo "Expected jsc, test, compare, wpe-configure, or wpe" >&2; exit 2 ;;
esac
