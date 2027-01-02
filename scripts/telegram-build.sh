#!/usr/bin/env bash
# Build openflip-telegram for the phone: Telegram's own library, TDLib, and a few
# lines around it. Some of its source is made by programs that run on the builder first.
# Fetching is an explicit setup step. Everything else runs offline.
set -euo pipefail
if [[ $# -lt 2 || ($2 == --fetch && $# != 2) ]]; then
    echo 'Usage: bash scripts/telegram-build.sh WORK --fetch | WORK OUTPUT_DIR [COMPILER]' >&2
    exit 2
fi
here=$(dirname "$(dirname "$(realpath -e "$0")")")
work=$(realpath -e "$1")
# 1.8.73. They only tag every few years, and say to use this branch.
commit=6552583d19aa88d4d623e964d942b0a6e60ba02b
patch=$here/native/talk/telegram/tdlib.patch
td=$work/td-$commit-$(sha256sum "$patch" | cut -c1-8)
if [[ $2 == --fetch ]]; then
    if [[ ! -f $td/CMakeLists.txt ]]; then
        rm -rf "$td.part"
        git init --quiet "$td.part"
        git -C "$td.part" fetch --quiet --depth 1 https://github.com/tdlib/td "$commit"
        git -C "$td.part" checkout --quiet --detach FETCH_HEAD
        rm -rf "$td.part/.git"
        patch -d "$td.part" -p1 --quiet < "$patch"
        mv "$td.part" "$td"
    fi
    echo OPENFLIP_TELEGRAM_SOURCE_OK
    exit 0
fi
mkdir -p "$2"
out=$(realpath -e "$2")
cc=${3:-$work/rootfs/host/bin/arm-linux-gcc}
cxx=${cc%gcc}g++
for tool in cmake gperf; do command -v "$tool" > /dev/null || { echo "Needs $tool, for Telegram's library" >&2; exit 1; }; done
for lib in ssl crypto z; do
    "$cc" -print-file-name="lib$lib.so" | grep -q / || { echo "Missing lib$lib in the phone's packages" >&2; exit 1; }
done
jobs=${JOBS:-$(nproc)}

# A folder that was made from another state of its source can't be used again.
for made in host phone; do
    if [[ -f $out/$made/CMakeCache.txt ]] && ! grep -qxF "CMAKE_HOME_DIRECTORY:INTERNAL=$td" "$out/$made/CMakeCache.txt"; then rm -rf "${out:?}/$made"; fi
done

# What writes the source of its interface. It lands beside the rest.
if [[ ! -f $td/.written ]]; then
    cmake -S "$td" -B "$out/host" -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS_DEBUG=-O0 > "$out/host.log"
    cmake --build "$out/host" --target prepare_cross_compiling -j"$jobs" >> "$out/host.log"
    touch "$td/.written"
fi

sys=$("$cc" -print-sysroot)
c="-mcpu=cortex-a7 -mfpu=neon-vfpv4 -ffunction-sections -fdata-sections -fvisibility=hidden -ffile-prefix-map=$td=/td -ffile-prefix-map=$here=/openflip"
cat > "$out/phone.cmake" << EOF
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR armv7)
set(CMAKE_C_COMPILER "$cc")
set(CMAKE_CXX_COMPILER "$cxx")
set(CMAKE_FIND_ROOT_PATH "$sys")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
EOF
cmake -S "$td" -B "$out/phone" -DCMAKE_TOOLCHAIN_FILE="$out/phone.cmake" -DCMAKE_BUILD_TYPE=MinSizeRel -DCMAKE_C_FLAGS="$c" -DCMAKE_CXX_FLAGS="$c" \
    -DOPENSSL_ROOT_DIR="$sys/usr" > "$out/phone.log"
cmake --build "$out/phone" --target tdjson_static -j"$jobs" >> "$out/phone.log"
libraries=$(find "$out/phone" -name 'lib*.a')
# shellcheck disable=SC2086
"$cc" $c -Os -Wall -Wextra -Werror -std=gnu11 -DTDJSON_STATIC_DEFINE -I"$td" -I"$td/td/generate/auto" -I"$out/phone" -c "$here/native/talk/telegram/telegram.c" -o "$out/telegram.o"
# shellcheck disable=SC2086
"$cxx" -s -Wl,--gc-sections,--as-needed "$out/telegram.o" -Wl,--start-group $libraries -Wl,--end-group -lssl -lcrypto -lz -lpthread -o "$out/openflip-telegram"
echo "OPENFLIP_TELEGRAM_BUILD_OK $(stat -c %s "$out/openflip-telegram")"
