#!/usr/bin/env bash
# Build openflip-flipchat for the phone. It is in Rust, and its libraries come as
# source from crates.io with the digests of Cargo.lock. Fetching is an explicit setup
# step. Everything else runs offline.
set -euo pipefail
if [[ $# == 0 || $# == 1 || ($2 == --fetch && $# != 2) ]]; then
    echo 'Usage: bash scripts/flipchat-build.sh WORK --fetch | OUTPUT_DIR [COMPILER]' >&2
    exit 2
fi
rust=1.100.1
target=armv7-unknown-linux-gnueabihf
here=$(dirname "$(dirname "$(realpath -e "$0")")")
work=$(realpath -e "$1")
crate=$here/native/flipchat/service
command -v rustup > /dev/null || { echo 'Needs rustup, from https://rustup.rs or your distribution' >&2; exit 1; }
export CARGO_HOME=$work/cargo
mkdir -p "$CARGO_HOME"
if [[ $2 == --fetch ]]; then
    rustup toolchain install "$rust" --profile minimal --target "$target" --no-self-update > /dev/null
    # Some of them also run on the builder.
    host=$(rustc "+$rust" -vV | sed -n 's/^host: //p')
    cargo "+$rust" fetch --quiet --locked --target "$target" --target "$host" --manifest-path "$crate/Cargo.toml"
    echo "OPENFLIP_FLIPCHAT_SOURCE_OK"
    exit 0
fi
mkdir -p "$2"
out=$(realpath -e "$2")
cc=${3:-$work/rootfs/host/bin/arm-linux-gcc}
libraries=$("$cc" -print-sysroot)/usr/lib
for lib in opus asound sqlite3; do
    "$cc" -print-file-name="lib$lib.so" | grep -q / || { echo "Missing lib$lib in the phone's packages" >&2; exit 1; }
done
# Names of folders on the builder don't belong into the program.
flags=(-C linker="$cc" -C target-cpu=cortex-a7 --remap-path-prefix="$CARGO_HOME=/cargo" --remap-path-prefix="$here=/openflip")
name=${target//-/_}
env "CC_$name=$cc" "AR_$name=$("$cc" -print-prog-name=ar)" "CFLAGS_$name=-mcpu=cortex-a7 -mfpu=neon-vfpv4 -ffile-prefix-map=$CARGO_HOME=/cargo -ffile-prefix-map=$here=/openflip" \
    "CARGO_TARGET_${name^^}_RUSTFLAGS=${flags[*]}" SQLITE3_LIB_DIR="$libraries" CARGO_TARGET_DIR="$out/target" \
    cargo "+$rust" build --quiet --release --locked --offline --target "$target" --manifest-path "$crate/Cargo.toml"
cp "$out/target/$target/release/openflip-flipchat" "$out/openflip-flipchat"
echo "OPENFLIP_FLIPCHAT_BUILD_OK $(stat -c %s "$out/openflip-flipchat")"
