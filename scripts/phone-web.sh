#!/usr/bin/env bash
# Stages only files within a new private session. No installation or phone I/O.
set -euo pipefail
export WORK=$1
target=$2
work=$WORK
root=$PWD
source scripts/web-paths.sh
playback=${WPE_PLAYBACK:-0}
audit=()
sdk=$WORK/wpe-sdk
if [[ $playback == 1 ]]; then
    sdk=$WORK/wpe-sdk-playback
    WPE_OUT="$WORK/build/wpe-playback-$revision"
    audit+=(--playback)
elif [[ $playback != 0 ]]; then
    echo "Invalid WPE_PLAYBACK" >&2
    exit 2
fi
export WPE_OUT
usr=$target/usr
units=$usr/lib/systemd/system
python3 -B scripts/web-kernel-check.py "$3" --sdk "$sdk" --wpe "$WPE_OUT"
# Keep the handset's service allowlist. No SDK login, getty, udev or network units.
layer=$target/../web-layer
bash scripts/web-layer.sh "$WORK" "$layer"
rsync -a "$layer/" "$target/"
rm -r "$layer"
mkdir -p "$usr/share/ca-certificates"
rsync -a "$sdk/target/usr/share/ca-certificates/" "$usr/share/ca-certificates/"
# Bubblewrap mounts these directories independently. Relative links through
# /usr can disappear in the sandbox even if a static dependency audit passes.
mkdir -p "$usr/share/openflip" "$target/etc/ssl/certs"
install -m 0644 "$sdk/target/etc/ssl/certs/ca-certificates.crt" "$target/etc/ssl/certs/"
install -m 0644 board/armv7/overlay/etc/machine-info "$target/etc/"
python3 -B scripts/web-runtime-audit.py "${audit[@]}" "$target"
"$sdk/host/bin/arm-linux-gcc" -std=c11 -D_FILE_OFFSET_BITS=64 -Os -Wall -Wextra -Werror \
    native/web/tool-probe.c -o "$usr/bin/openflip-test-client"
"$sdk/host/bin/arm-linux-gcc" -std=c11 -D_FILE_OFFSET_BITS=64 -Os -Wall -Wextra -Werror \
    tests/web/portal.c -o "$usr/bin/openflip-test-portal"
# Temporary, isolated profile. No credentials, radio service or live requests.
python3 -B scripts/portal-snapshot.py "$usr/share/openflip/wikipedia.html"
echo OPENFLIP_OFFLINE_TRIAL=1 >> "$target/etc/openflip-web.env"
if grep -Eq '^ofweb:|^[^:]*:[^:]*:988:' "$target/etc/"{passwd,group}; then exit 1; fi
echo 'ofweb:x:988:988:Web test:/run/openflip-web:/bin/false' >> "$target/etc/passwd"
echo 'ofweb:x:988:' >> "$target/etc/group"
# Sound goes straight to ALSA. Its devices belong to this group.
sed -i -E '/^audio:/{s/:$/:ofweb/;t;s/$/,ofweb/}' "$target/etc/group"
install -m 0644 board/nokia-beatles/units/openflip-web.socket "$units/"
# This system lives in memory itself, and its kernel may have no compressed memory.
# So a page gets less here, or it stops the whole phone.
mkdir -p "$units/openflip-web@.service.d"
# The test log also says why a page ended. systemd passes the result only to a
# unit that one service alone can start, and for one of the two outcomes.
"$sdk/host/bin/arm-linux-gcc" -std=c11 -D_FILE_OFFSET_BITS=64 -Os -Wall -Wextra -Werror \
    native/probe/web-end.c -o "$usr/bin/openflip-web-end"
printf '[Unit]\nOnSuccess=openflip-web-ok@%%i.service\nOnFailure=openflip-web-bad@%%i.service\n[Service]\nMemoryMax=256M\nMemorySwapMax=0\n' \
    > "$units/openflip-web@.service.d/ram.conf"
for end in ok bad; do
    printf '[Unit]\nDefaultDependencies=no\n[Service]\nType=oneshot\nExecStart=/usr/bin/openflip-web-end\n' > "$units/openflip-web-$end@.service"
done
# A small systemd boot with no basic.target or general services.
sed -i '/^\[Unit\]/a DefaultDependencies=no' "$units"/openflip-web{.socket,@.service}
sed -i '/^DefaultDependencies=no/a Requires=openflip-web.socket\nAfter=openflip-web.socket' \
    "$units"/openflip{,-test}.service
sed -i 's/--handset$/--web-handset/;s/^RuntimeMaxSec=315s$/RuntimeMaxSec=75s/' "$units/openflip.service"
sed -i '/^ExecStart=/i ExecStartPre=/usr/bin/openflip-test-portal\nExecStartPre=/usr/bin/openflip-test-client' "$units/openflip-test.service"
sed -i 's/^StandardOutput=null/StandardOutput=tty/;s/^StandardError=null/StandardError=tty/' "$units/openflip-test.service"
