#!/usr/bin/env bash
# Stage only offline code and runtime libraries, never an updater or a disk image.
set -euo pipefail
work=$1
sdk="$work/rootfs"
dest=out/nokia-beatles/stock-test
mkdir -p "$dest"
cc="$sdk/host/bin/arm-linux-gcc"
"$cc" -std=c11 -Wall -Wextra -Werror -Os -static -s native/probe/measure.c -o "$dest/measure"
"$cc" -std=c11 -Wall -Wextra -Werror -Os -static -s -I"$work/lvgl-9.4.0" -I"$work" \
    -Inative -DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE native/shell.c native/handset.c native/cover.c native/power.c \
    native/vt323_*.c native/ink_*.c "$work/lvgl-arm/lib/liblvgl.a" -lm -o "$dest/lvgl"
qemu-arm -cpu cortex-a7 "$dest/lvgl" --self-test > "$dest/expected.txt"
grep -x OPENFLIP_LVGL_OK "$dest/expected.txt"
if [[ ${2:-} == --jsc ]]; then
    root=$(pwd)
    source scripts/web-paths.sh
    jsc=$JSC_OUT
    for file in "$sdk/staging/lib/"{ld-linux-armhf.so.3,libc.so.6,libm.so.6,libgcc_s.so.1,libatomic.so.1} \
                "$sdk/staging/usr/lib/"{libstdc++.so.6,libicuuc.so.78,libicudata.so.78,libicui18n.so.78} \
                "$jsc/bin/jsc" "$jsc/lib/libJavaScriptCore.so.1"; do
        "$sdk/host/bin/arm-linux-strip" --strip-unneeded -o "$dest/$(basename "$file")" "$file"
    done
    cp tests/web/{engine,handset}.js "$dest/"
    # Run the actual stripped payload and its loader before enabling device tests.
    localtest=$(mktemp -d "$work/stock.XXXXXXXX")
    trap 'rm -f -- "$localtest/engine.js"; rmdir -- "$localtest"' EXIT
    cp "$dest/engine.js" "$localtest/"
    set -a
    source webkit/nokia-beatles.env
    set +a
    (cd "$dest" && timeout 120s qemu-arm -cpu cortex-a7 ./ld-linux-armhf.so.3 \
        --library-path . ./jsc --reportCompileTimes=1 --dumpBBQDisassembly=1 \
        --useConcurrentJIT=false "$localtest/engine.js") > "$dest/qemu.log" 2>&1
    for tier in 'using Baseline' 'using DFG' 'Generated BBQ' 'OPENFLIP_WEB_ENGINE_OK'; do
        grep -qF "$tier" "$dest/qemu.log"
    done
    echo OPENFLIP_STOCK_JSC_KIT_OK
fi
