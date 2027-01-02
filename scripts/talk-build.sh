#!/usr/bin/env bash
# Build openflip-talk for the phone. It is in Rust, and its libraries come as
# source from crates.io with the digests of Cargo.lock, and from Signal and Whisperfish
# by their commits. Fetching is an explicit setup step. Everything else runs offline.
#
#     bash scripts/talk-build.sh --source      # what a build on a PC needs, once
set -euo pipefail
if [[ $# == 0 || ($# == 1 && $1 != --source) || (${2:-} == --fetch && $# != 2) ]]; then
    echo 'Usage: bash scripts/talk-build.sh --source | WORK --fetch | WORK OUTPUT_DIR [COMPILER]' >&2
    exit 2
fi
rust=1.100.1
target=armv7-unknown-linux-gnueabihf
here=$(dirname "$(dirname "$(realpath -e "$0")")")
crate=$here/native/talk/service

# The library for Signal, with our patches
signal=e9c7fdb66bbeb7fac3f117059cbff4e4168d0888
source_signal()
{
    local to=$crate/libsignal-service stamp
    stamp="$signal $(cat "$crate"/patches/*.patch | sha256sum)"
    [[ $(cat "$to/.openflip" 2> /dev/null) == "$stamp" ]] && return
    rm -rf "$to"
    git init --quiet "$to"
    git -C "$to" fetch --quiet --depth 1 https://github.com/whisperfish/libsignal-service-rs "$signal"
    git -C "$to" checkout --quiet --detach FETCH_HEAD
    git -C "$to" apply "$crate"/patches/*.patch
    rm -rf "$to"/{.git,examples,AGENTS.md}
    echo "$stamp" > "$to/.openflip"
}
if [[ $1 == --source ]]; then source_signal; echo OPENFLIP_TALK_SOURCE_OK; exit 0; fi
work=$(realpath -e "$1")
command -v rustup > /dev/null || { echo 'Needs rustup, from https://rustup.rs or your distribution' >&2; exit 1; }
export CARGO_HOME=$work/cargo
mkdir -p "$CARGO_HOME"
if [[ $2 == --fetch ]]; then
    source_signal
    rustup toolchain install "$rust" --profile minimal --target "$target" --no-self-update > /dev/null
    # Some of them also run on the builder.
    host=$(rustc "+$rust" -vV | sed -n 's/^host: //p')
    cargo "+$rust" fetch --quiet --locked --target "$target" --target "$host" --manifest-path "$crate/Cargo.toml"
    echo "OPENFLIP_TALK_SOURCE_OK"
    exit 0
fi
mkdir -p "$2"
out=$(realpath -e "$2")
cc=${3:-$work/rootfs/host/bin/arm-linux-gcc}
cxx=${cc%gcc}g++
for tool in cmake clang protoc; do command -v "$tool" > /dev/null || { echo "Needs $tool, for the libraries of Signal" >&2; exit 1; }; done
libraries=$("$cc" -print-sysroot)/usr/lib
for lib in opus asound sqlite3; do
    "$cc" -print-file-name="lib$lib.so" | grep -q / || { echo "Missing lib$lib in the phone's packages" >&2; exit 1; }
done
# Names of folders on the builder don't belong into the program.
flags=(-C linker="$cc" -C target-cpu=cortex-a7 --remap-path-prefix="$CARGO_HOME=/cargo" --remap-path-prefix="$here=/openflip")
c="-mcpu=cortex-a7 -mfpu=neon-vfpv4 -ffile-prefix-map=$CARGO_HOME=/cargo -ffile-prefix-map=$out=/talk -ffile-prefix-map=$here=/openflip"
# Signal's BoringSSL is built with CMake, which would take the builder's own compiler.
cat > "$out/phone.cmake" << EOF
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR armv7)
set(CMAKE_C_COMPILER "$cc")
set(CMAKE_CXX_COMPILER "$cxx")
set(CMAKE_ASM_COMPILER "$cc")
EOF
name=${target//-/_}
env "CC_$name=$cc" "CXX_$name=$cxx" "AR_$name=$("$cc" -print-prog-name=ar)" "CFLAGS_$name=$c" "CXXFLAGS_$name=$c" \
    "CMAKE_TOOLCHAIN_FILE_$name=$out/phone.cmake" "BINDGEN_EXTRA_CLANG_ARGS_$name=--sysroot=$("$cc" -print-sysroot)" \
    "CARGO_TARGET_${name^^}_RUSTFLAGS=${flags[*]}" SQLITE3_LIB_DIR="$libraries" CARGO_TARGET_DIR="$out/target" \
    cargo "+$rust" build --quiet --release --locked --offline --target "$target" --manifest-path "$crate/Cargo.toml"
cp "$out/target/$target/release/openflip-talk" "$out/openflip-talk"
echo "OPENFLIP_TALK_BUILD_OK $(stat -c %s "$out/openflip-talk")"
