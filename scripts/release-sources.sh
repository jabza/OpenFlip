#!/usr/bin/env bash
# Collect the source and the licences of one release. Everyone who gets an image
# has the right to them, see THIRD-PARTY.md.
# Usage: bash scripts/release-sources.sh WORK LK2ND_CACHE OUT.tar [BROWSER.tar]
#        bash scripts/release-sources.sh WORK --browser BROWSER.tar
# The second form is for the job that builds the browser's libraries.
# Buildroot lists its own packages. Everything built outside Buildroot is named
# here by hand, so a new one needs a line in this file.
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(realpath "$1") out=$(realpath -m "$3")
stage=$(mktemp -d "$work/sources.XXXXXXXX")
trap 'rm -rf "$stage"' EXIT
dir="$stage/openflip-sources"
mkdir "$dir"
export BR2_DL_DIR="$work/dl"

packages() {    # Buildroot's output, and its name in the archive
    make -s -C "$work/buildroot-2026.11" O="$work/$1" legal-info > "$stage/log" 2>&1 || { tail -20 "$stage/log" >&2; exit 1; }
    mkdir "$dir/$2"
    # Hard links where possible. The host directories only hold build tools.
    cp -rl "$work/$1/legal-info/"{README,manifest.csv,licenses,sources,buildroot.config} "$dir/$2/"
    # A binary compiler is not source. Its glibc and libgcc are linked below.
    rm -rf "$dir/$2/sources/"toolchain-external-*
}
pack() {
    mkdir -p "$(dirname "$out")"
    tar -C "$stage" --sort=name --owner=0 --group=0 --numeric-owner --mtime=@0 -cf "$out" openflip-sources
    echo "OPENFLIP_SOURCES_OK $(stat -c %s "$out") bytes"
}

if [[ $2 == --browser ]]; then
    packages wpe-sdk-playback browser
    pack
    exit
fi
loader=$(realpath "$2")
lk2nd=cf45aefd22d744b2bf9b39455afae697ce430063
packages handset/rootfs system
if [[ ${4:-} ]]; then
    tar -C "$stage" -xf "$4"
fi
hardlink -q "$dir"    # many packages are in both
mkdir "$dir/outside-buildroot"
git archive --prefix=openflip/ -o "$dir/outside-buildroot/openflip.tar.gz" HEAD
git -C "$loader/src" archive --prefix=lk2nd/ -o "$dir/outside-buildroot/lk2nd.tar.gz" "$lk2nd"
cp "$loader/bootloader/lk2nd/nokia-beatles.patch" "$dir/outside-buildroot/lk2nd-nokia-beatles.patch"
cp -l "$work"/downloads/{linux,lvgl,buildroot}-*.tar.* "$dir/outside-buildroot/"
for file in "$work"/{quirc-*,mupdf-*,libwebp-*}.tar.gz "$work"/*.deb; do [[ ! -e $file ]] || cp "$file" "$dir/outside-buildroot/"; done
# The Rust libraries of openflip-flipchat, as crates.io keeps them
mkdir "$dir/outside-buildroot/crates"
cp "$work"/cargo/registry/cache/*/*.crate "$dir/outside-buildroot/crates/"
python3 - "$work/handset/rootfs/host/opt/ext-toolchain/summary.csv" > "$dir/README.md" <<'PY'
import csv, subprocess, sys
tools = {row['PACKAGE']: row for row in csv.DictReader(open(sys.argv[1], newline=''))}
commit = subprocess.check_output(['git', 'rev-parse', 'HEAD'], text=True).strip()
webkit = open('webkit/revision').read().split()[0]
print(f'''# Source of this OpenFlip release

Built from https://github.com/jabza/OpenFlip/tree/{commit}

- `system` and `browser`: Buildroot's packages with their source, patches and licences
- `outside-buildroot`: OpenFlip, Linux, LVGL, quirc, MuPDF, libwebp, the Rust libraries of openflip-flipchat in `crates`, Buildroot itself, and the lk2nd boot loader with its board patch
- WPE WebKit with its changes: https://github.com/jabza/webkit-wpe-arm32/tree/{webkit}
''')
for name in ('glibc', 'gcc-final'):
    row = tools[name]
    print(f"- {name} {row['VERSION']}, from Bootlin's compiler: {row['SOURCE SITE']}, {row['SOURCE ARCHIVE']}")
PY
pack
