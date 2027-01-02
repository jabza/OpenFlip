#!/bin/sh
# Reads the browser's programs and libraries once, half a minute after the start and
# only while nothing else wants the processor. The kernel keeps them unpacked as long
# as nobody needs the memory, so the first page opens as soon as later ones do.
# ICU's data stays out: 32 MiB, of which a page needs little.
set -eu
root=${OPENFLIP_ROOT:-}
free=$(sed -n 's/^MemAvailable: *\([0-9]*\) kB/\1/p' "${OPENFLIP_MEMINFO:-/proc/meminfo}")
if [ "$free" -lt 200000 ]; then
    echo "web-early: only $((free / 1024)) MiB are free" >&2
    exit 0
fi
{
    "$root/lib/ld-linux-armhf.so.3" --list "$root/usr/bin/openflip-web-host" | sed -n 's/.* => \(\/[^ ]*\) .*/\1/p'
    # These are opened by name while it runs.
    for file in "$root"/usr/bin/openflip-web-host "$root"/usr/libexec/wpe-webkit-2.0/* "$root"/usr/lib/libgallium-*.so \
        "$root"/usr/lib/gbm/*.so "$root"/usr/lib/gio/modules/*.so "$root"/usr/lib/openflip-web/* "$root"/usr/lib/gstreamer-1.0/*.so; do
        if [ -f "$file" ]; then echo "$file"; fi
    done
} | grep -v /libicudata | sort -u | while read -r file; do cat "$file"; done > /dev/null
