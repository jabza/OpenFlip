#!/usr/bin/env bash
set -euo pipefail
work=$2
case "$1" in
  linux)
    name=linux-6.18.71
    url=https://cdn.kernel.org/pub/linux/kernel/v6.x/$name.tar.xz
    hash=d11c81147c62c5e79497a5b21c53e157cc76ffca768b677f52d8433664896536 ;;
  buildroot)
    name=buildroot-2026.11
    url=https://buildroot.org/downloads/$name.tar.xz
    hash=55ca95e9c864403ebd87e346110a68d8c079644e9922cd886872674e4797d616 ;;
  lvgl)
    name=lvgl-9.4.0
    url=https://codeload.github.com/lvgl/lvgl/tar.gz/refs/tags/v9.4.0
    hash=932c864de98431b38c5758a87f1de12bbee7b76943b8312bcf13d2f29ac14627 ;;
  reference)
    # Public reference only. Never include this unported tree in boot media.
    url=https://code.luxferre.top/luxferre/bananarchy/raw/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/devices/nokia-beatles/qcom-msm8905-nokia-beatles.dts
    hash=6da2ce8b52af63a43a7b9de2269c0a04ef7b2a6e4d9f406e26a0d4f2c6d1634d ;;
  *) exit 2 ;;
esac
mkdir -p "$work/downloads"
file="$work/downloads/${url##*/}"
if [[ $1 == lvgl ]]; then file="$work/downloads/$name.tar.gz"; fi
if [[ ! -f $file ]]; then
    curl --fail --location --retry 3 --output "$file.part" "$url"
    echo "$hash  $file.part" | sha256sum --check
    mv "$file.part" "$file"
fi
echo "$hash  $file" | sha256sum --check
if [[ $1 != reference ]]; then
    tar -xf "$file" -C "$work"
fi
