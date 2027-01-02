#!/usr/bin/env bash
# Build openflip-talk and openflip-calls for the phone. They are in Rust, and their
# libraries come as source from crates.io with the digests of Cargo.lock, and from Signal
# and Whisperfish by their commits. Fetching is an explicit setup step. Everything else
# runs offline. The one for calls also needs what scripts/webrtc-build.sh makes.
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
talk=$here/native/talk

# A library with our patches: for which program, its name, from where, and the commit
source_of()
{
    local crate=$talk/$1 to=$talk/$1/$2 stamp
    stamp="$4 $(cat "$crate"/patches/*.patch | sha256sum)"
    [[ $(cat "$to/.openflip" 2> /dev/null) == "$stamp" ]] && return
    rm -rf "$to"
    git init --quiet "$to"
    git -C "$to" fetch --quiet --depth 1 "$3" "$4"
    git -C "$to" checkout --quiet --detach FETCH_HEAD
    git -C "$to" apply "$crate"/patches/*.patch
    rm -rf "$to"/{.git,examples,AGENTS.md}
    echo "$stamp" > "$to/.openflip"
}
sources()
{
    source_of service libsignal-service https://github.com/whisperfish/libsignal-service-rs e9c7fdb66bbeb7fac3f117059cbff4e4168d0888
    source_of calls ringrtc https://github.com/signalapp/ringrtc 60446f058984e3ae954f8b93914995e907ced2d4 # v2.79.0
}
if [[ $1 == --source ]]; then sources; echo OPENFLIP_TALK_SOURCE_OK; exit 0; fi
work=$(realpath -e "$1")
command -v rustup > /dev/null || { echo 'Needs rustup, from https://rustup.rs or your distribution' >&2; exit 1; }
export CARGO_HOME=$work/cargo
mkdir -p "$CARGO_HOME"
if [[ $2 == --fetch ]]; then
    sources
    rustup toolchain install "$rust" --profile minimal --target "$target" --no-self-update > /dev/null
    # Some of them also run on the builder.
    host=$(rustc "+$rust" -vV | sed -n 's/^host: //p')
    for crate in service calls; do cargo "+$rust" fetch --quiet --locked --target "$target" --target "$host" --manifest-path "$talk/$crate/Cargo.toml"; done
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
build()
{
    env "CC_$name=$cc" "CXX_$name=$cxx" "AR_$name=$("$cc" -print-prog-name=ar)" "CFLAGS_$name=$c" "CXXFLAGS_$name=$c" \
        "CMAKE_TOOLCHAIN_FILE_$name=$out/phone.cmake" "BINDGEN_EXTRA_CLANG_ARGS_$name=--sysroot=$("$cc" -print-sysroot)" \
        "CARGO_TARGET_${name^^}_RUSTFLAGS=${flags[*]}" SQLITE3_LIB_DIR="$libraries" CARGO_TARGET_DIR="$out/target" OUTPUT_DIR="$out/webrtc" \
        cargo "+$rust" build --quiet --release --locked --offline --target "$target" --manifest-path "$talk/$1/Cargo.toml"
    cp "$out/target/$target/release/$2" "$out/$2"
    echo "OPENFLIP_TALK_BUILD_OK $2 $(stat -c %s "$out/$2")"
}
build service openflip-talk
webrtc=$work/webrtc/arm/libwebrtc.a
[[ -f $webrtc ]] || { echo "Without calls, since there is no $webrtc. See scripts/webrtc-build.sh" >&2; exit 0; }
mkdir -p "$out/webrtc/release/obj"
ln -sf "$webrtc" "$out/webrtc/release/obj/libwebrtc.a"
build calls openflip-calls
