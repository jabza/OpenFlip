#!/usr/bin/env bash
# Build only the decoder. No upstream scripts, demos or camera programs run.
# Fetching is an explicit setup step. Handset builds always run offline here.
set -euo pipefail
[[ $# == 2 ]] || { echo 'Usage: bash scripts/qr-build.sh WORK --fetch|OUTPUT_DIR' >&2; exit 2; }
work=$(realpath -e "$1")
pin=92ebeb5430247769c13c7836e6855fd75b75c850
digest=8a4e32f6bcc16486529080e1fcb77ebebb4c66d55da61829bd976f8f3521822b
archive="$work/quirc-$pin.tar.gz"
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
if [[ $2 == --fetch && ! -e $archive && ! -L $archive ]]; then
    curl --proto '=https' --fail --silent --show-error --max-time 45 --max-filesize 1048576 \
        "https://codeload.github.com/dlbeer/quirc/tar.gz/$pin" -o "$scratch/source.tar.gz"
    echo "$digest  $scratch/source.tar.gz" | sha256sum --check --status
    # Never overwrite a concurrent download or an existing mismatched archive.
    mv -n "$scratch/source.tar.gz" "$archive"
fi
if [[ ! -f $archive || -L $archive ]]; then
    echo 'Missing quirc source. Run bash scripts/qr-build.sh WORK --fetch' >&2
    exit 1
fi
cp "$archive" "$scratch/verified.tar.gz"
echo "$digest  $scratch/verified.tar.gz" | sha256sum --check --status ||
    { echo 'Wrong pinned quirc source digest' >&2; exit 1; }
if [[ $2 == --fetch ]]; then echo "OPENFLIP_QUIRC_SOURCE_OK $pin"; exit 0; fi
mkdir -p "$2"
out=$(realpath -e "$2")
cd "$scratch"
tar -xzf verified.tar.gz --strip-components=1 --no-same-owner \
    "quirc-$pin/LICENSE" "quirc-$pin/lib/"{quirc.h,quirc_internal.h,quirc.c,identify.c,decode.c,version_db.c}
cc="$work/rootfs/host/bin/arm-linux-gcc"
ar="$work/rootfs/host/bin/arm-linux-ar"
# A third less work than -Os with doubles, for 4 KB more code.
"$cc" -std=c11 -O3 -mcpu=cortex-a7 -mfpu=neon-vfpv4 -DQUIRC_FLOAT_TYPE=float -DQUIRC_USE_TGMATH -Ilib -c lib/{quirc,identify,decode,version_db}.c
"$ar" rcsD libquirc.a quirc.o identify.o decode.o version_db.o
install -m 0644 libquirc.a lib/quirc.h "$out/"
install -m 0644 LICENSE "$out/quirc.LICENSE"
echo "OPENFLIP_QUIRC_ARM_OK $pin"
