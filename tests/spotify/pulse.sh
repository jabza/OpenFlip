#!/bin/sh
# The sound of Spotify's player on this PC, without the player and without a card.
# Needs the headers of ALSA and PulseAudio (libasound2-dev, libpulse-dev).
set -eu
cd "$(dirname "$0")/../.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
flags="-std=gnu11 -Wall -Wextra -Werror -O1 -g -D_TIME_BITS=64 -D_FILE_OFFSET_BITS=64 -fsanitize=address,undefined"
cc -fsyntax-only tests/spotify/pulse-abi.c
# shellcheck disable=SC2086
cc $flags tests/spotify/pulse-test.c tests/spotify/asound-fake.c native/spotify/pulse.c native/spotify/resample.c -lm -pthread -o "$out/test"
"$out/test"
