#!/usr/bin/env bash
# The browser as a folder that goes over the root of a phone image: the host,
# the engine, the libraries of both, fonts and settings. No unit, no account, no
# certificates and nothing for a test. Whoever joins it runs web-runtime-audit.py
# on the whole root.
#   WPE_PLAYBACK=1 scripts/web-layer.sh WORK NEW-FOLDER
set -euo pipefail
[[ $# == 2 && -d $1 && ! -e $2 ]] || { echo "Usage: $0 WORK NEW-FOLDER" >&2; exit 2; }
export WORK=$1
layer=$2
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
usr=$layer/usr
cmake -DHEADER="$WPE_OUT/cmakeconfig.h" -DPLAYBACK="$playback" -P scripts/check-wpe-profile.cmake
python3 -B scripts/web-runtime-audit.py "${audit[@]}" --base "$sdk/target"
mkdir -p "$usr"/{bin,lib,share} "$layer/etc"
cp -a "$sdk/target/usr/bin/"{bwrap,xdg-dbus-proxy} "$usr/bin/"
cp -a "$sdk/target/usr/lib/"*.so* "$usr/lib/"
if [[ -f $sdk/target/usr/lib/gbm/dri_gbm.so ]]; then
    # For the GPU: the part of Mesa that it loads by name, a check of what the
    # GPU draws, and the GPU's own program.
    install -Dm755 "$sdk/target/usr/lib/gbm/dri_gbm.so" "$usr/lib/gbm/dri_gbm.so"
    read -ra gl <<< "$("$sdk/host/bin/pkg-config" --cflags --libs gbm egl glesv2 libdrm)"
    "$sdk/host/bin/arm-linux-gcc" -std=c11 -O2 -s -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -mthumb \
        -D_FILE_OFFSET_BITS=64 -Wall -Wextra -Werror native/probe/gpu.c native/web/film-scale.c "${gl[@]}" -lm -o "$usr/bin/openflip-gpu"
    python3 -B scripts/gpu-firmware.py "$layer"
fi
if [[ $playback == 1 ]]; then
    cp -a "$sdk/target/usr/share/alsa" "$usr/share/"
    python3 -B - "$sdk/target" "$layer" <<'PY'
from pathlib import Path
import runpy, shutil, sys
sdk, layer = map(Path, sys.argv[1:])
audit = runpy.run_path("scripts/web-runtime-audit.py")
(layer / "usr/lib/gstreamer-1.0").mkdir()
for name in audit["PLAYBACK_MODULES"]:
    shutil.copyfile(audit["target_file"](sdk, name), layer / name.lstrip("/"))
PY
fi
for entry in lib/gio share/{X11,glib-2.0,mime}; do
    mkdir -p "$usr/$entry"
    rsync -a "$sdk/target/usr/$entry/" "$usr/$entry/"
done
# GLib opens every module to ask what it's for, unless this file says so. The TLS module brings
# 9 libraries, which only the network's process needs.
echo "libgiognutls.so: gio-tls-backend" > "$usr/lib/gio/modules/giomodule.cache"
install -Dm644 -t "$layer/etc/fonts" native/web/fonts.conf
install -Dm644 -t "$usr/share/fonts/dejavu" "$sdk/target/usr/share/fonts/dejavu/"DejaVuSans{,-Bold}.ttf
DESTDIR="$layer" cmake --install "$WPE_OUT" --strip > "$layer.log"
film=()
if [[ $playback == 1 ]]; then film=(--film "$usr/lib/gstreamer-1.0/libgstopenflipfilm.so" --plugins "$usr/bin/openflip-web-plugins"); fi
python3 -B scripts/web-host-check.py --sdk "$sdk" --tool --link "$usr/bin/openflip-web-host" \
    --blocker "$usr/lib/openflip-web" "${film[@]}"
cat "$profile" > "$layer/etc/openflip-web.env"
if [[ $playback == 1 ]]; then
    # This Buildroot profile uses in-process registration. The host says where
    # the list of plugins is (native/web/plugins.h). Search only /usr.
    cat >> "$layer/etc/openflip-web.env" <<'ENV'
GST_PLUGIN_SYSTEM_PATH_1_0=/usr/lib/gstreamer-1.0
GST_PLUGIN_PATH_1_0=
GST_REGISTRY_FORK=no
ENV
fi
du -sh "$layer"
