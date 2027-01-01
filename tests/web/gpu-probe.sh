#!/usr/bin/env bash
# Cross-compile only. The probe itself needs a real Adreno 304 render node.
set -euo pipefail
if [[ $# != 1 || -e $1 || -L $1 ]]; then
    echo "Usage: bash tests/web/gpu-probe.sh NEW_OUTPUT_PATH" >&2
    exit 2
fi
sdk="${WORK:-$HOME/.cache/openflip}/wpe-sdk/host/bin"
flags=$("$sdk/pkg-config" --cflags --libs gbm egl glesv2 libdrm)
read -ra args <<< "$flags"
"$sdk/arm-linux-gcc" -std=c11 -Os -D_FILE_OFFSET_BITS=64 -Wall -Wextra -Werror \
    "$(dirname "$0")/gpu-probe.c" "${args[@]}" -o "$1"
