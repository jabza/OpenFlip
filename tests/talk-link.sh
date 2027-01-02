#!/bin/sh
# The shell's end of Messages against the real service on this PC, without a network.
# Needs the headers of SQLite, and ffmpeg for a photo to send.
set -eu
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
(cd native/talk/service && cargo build --locked)
ffmpeg -v error -f lavfi -i testsrc=size=1200x900 -frames:v 1 "$out/photo.jpg"
cc -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -Inative \
    -DTALK_FOLDER="\"$out/talk\"" -DTALK_SOCKET="\"$out/talk.sock\"" -DTALK_LINKS="\"$out/open\"" \
    tests/talk-link.c native/talk/link.c native/phone/records.c native/phone/match.c -lsqlite3 -o "$out/test"
"$out/test" native/talk/service/target/debug/openflip-talk "$out/photo.jpg"
