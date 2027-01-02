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
cmake -DHEADER="$WPE_OUT/cmakeconfig.h" -DPLAYBACK="$playback" -P scripts/check-wpe-profile.cmake
python3 -B scripts/web-runtime-audit.py "${audit[@]}" --base "$sdk/target"
# Keep the handset's service allowlist. No SDK login, getty, udev or network units.
cp -a "$sdk/target/usr/bin/"{bwrap,xdg-dbus-proxy} "$usr/bin/"
cp -a --remove-destination "$sdk/target/usr/lib/"*.so* "$usr/lib/"
if [[ $playback == 1 ]]; then
    cp -a "$sdk/target/usr/share/alsa" "$usr/share/"
    python3 -B - "$sdk/target" "$target" <<'PY'
from pathlib import Path
import runpy, shutil, sys
sdk, target = map(Path, sys.argv[1:])
audit = runpy.run_path("scripts/web-runtime-audit.py")
(target / "usr/lib/gstreamer-1.0").mkdir()
for name in audit["PLAYBACK_MODULES"]:
    shutil.copyfile(audit["target_file"](sdk, name), target / name.lstrip("/"))
PY
fi
# This GnuTLS build uses the p11-kit provider to read the PEM bundle.
install -Dm755 "$sdk/target/usr/lib/pkcs11/p11-kit-trust.so" "$usr/lib/pkcs11/p11-kit-trust.so"
for entry in lib/gio share/{X11,fontconfig,fonts,glib-2.0,mime,ca-certificates,p11-kit}; do
    mkdir -p "$usr/$entry"
    rsync -a "$sdk/target/usr/$entry/" "$usr/$entry/"
done
# Bubblewrap mounts these directories independently. Relative links through
# /usr can disappear in the sandbox even if a static dependency audit passes.
mkdir -p "$usr/share/openflip" "$target/etc/ssl/certs"
cp -a "$sdk/target/etc/fonts" "$target/etc/"
install -m 0644 "$sdk/target/etc/ssl/certs/ca-certificates.crt" "$target/etc/ssl/certs/"
install -m 0644 board/armv7/overlay/etc/machine-info "$target/etc/"
DESTDIR="$target" cmake --install "$WPE_OUT" --strip > "$target/../install.log"
python3 -B scripts/web-host-check.py --sdk "$sdk" --tool --link "$usr/bin/openflip-web-host"
python3 -B scripts/web-runtime-audit.py "${audit[@]}" "$target"
"$sdk/host/bin/arm-linux-gcc" -std=c11 -D_FILE_OFFSET_BITS=64 -Os -Wall -Wextra -Werror \
    native/web/tool-probe.c -o "$usr/bin/openflip-test-client"
"$sdk/host/bin/arm-linux-gcc" -std=c11 -D_FILE_OFFSET_BITS=64 -Os -Wall -Wextra -Werror \
    tests/web/portal.c -o "$usr/bin/openflip-test-portal"
# Temporary, isolated profile. No credentials, radio service or live requests.
python3 -B scripts/portal-snapshot.py "$usr/share/openflip/wikipedia.html"
cat "$profile" > "$target/etc/openflip-web.env"
echo OPENFLIP_OFFLINE_TRIAL=1 >> "$target/etc/openflip-web.env"
if [[ $playback == 1 ]]; then
    # This Buildroot profile uses in-process registration. Keep its cache in
    # the service's private, transient RuntimeDirectory and search only /usr.
    cat >> "$target/etc/openflip-web.env" <<'ENV'
GST_PLUGIN_SYSTEM_PATH_1_0=/usr/lib/gstreamer-1.0
GST_PLUGIN_PATH_1_0=
GST_REGISTRY_FORK=no
GST_REGISTRY=/run/openflip-web/registry.bin
ENV
fi
if grep -Eq '^ofweb:|^[^:]*:[^:]*:988:' "$target/etc/"{passwd,group}; then exit 1; fi
echo 'ofweb:x:988:988:Web test:/run/openflip-web:/bin/false' >> "$target/etc/passwd"
echo 'ofweb:x:988:' >> "$target/etc/group"
# Sound goes straight to ALSA. Its devices belong to this group.
sed -i -E '/^audio:/{s/:$/:ofweb/;t;s/$/,ofweb/}' "$target/etc/group"
install -m 0644 board/nokia-beatles/units/openflip-web.socket "$units/"
# A small systemd boot with no basic.target or general services.
sed -i '/^\[Unit\]/a DefaultDependencies=no' "$units"/openflip-web{.socket,@.service}
sed -i '/^DefaultDependencies=no/a Requires=openflip-web.socket\nAfter=openflip-web.socket' \
    "$units"/openflip{,-test}.service
sed -i 's/--handset$/--web-handset/;s/^RuntimeMaxSec=315s$/RuntimeMaxSec=75s/' "$units/openflip.service"
sed -i '/^ExecStart=/i ExecStartPre=/usr/bin/openflip-test-portal\nExecStartPre=/usr/bin/openflip-test-client' "$units/openflip-test.service"
sed -i 's/^StandardOutput=null/StandardOutput=tty/;s/^StandardError=null/StandardError=tty/' "$units/openflip-test.service"
