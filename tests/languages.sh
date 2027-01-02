#!/bin/sh
# Draws every screen of the tests in every language and names the texts that are
# too long for their place. DIR keeps the frames, for scripts/frame-png.py.
#   tests/languages.sh SHELL DIR        SHELL is the PC build, see docs/development.md
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
shell=$(realpath "$1")
mkdir -p "$2"
for code in en $(cd "$root/lang" && ls *.po | sed 's/\.po$//'); do
    mkdir -p "$2/$code"
    (cd "$2/$code" && OPENFLIP_LANGUAGE=$([ "$code" = en ] && echo 0 ||
        sed -n 's/^"X-OpenFlip-Number: \([0-9]*\).*/\1/p' "$root/lang/$code.po") "$shell" --frames > log 2>&1) &
done
wait
for code in "$2"/*; do grep -q OPENFLIP_LVGL_OK "$code/log" || { echo "The tests failed in $code"; tail -3 "$code/log"; exit 1; }; done
python3 "$root/scripts/lang.py" --fit "$2"
