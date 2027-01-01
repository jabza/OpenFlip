#!/bin/sh
# Lab only. Run as the sandboxed web user before any account or page is
# opened. Retry only the local Wasm form, never replay a real navigation.
set -eu
unset OPENFLIP_WEB_RENDER_NODE OPENFLIP_RESUME_TRIAL
paint() {
    result=$(timeout -k 2 50 openflip-web-smoke) || return 1
    printf '%s\n' "$result" >&2
    printf '%s\n' "$result" | grep -qx OPENFLIP_WPE_PAINT_OK || return 1
    printf '%s\n' "$result" | grep -qx OPENFLIP_WPE_HOST_OK || return 1
    if [ -n "${OPENFLIP_WEB_RENDER_NODE:-}" ]; then
        printf '%s\n' "$result" | grep -qx OPENFLIP_WPE_DMABUF_OK || return 1
    fi
}

if inventory=$(timeout -k 2 10 openflip-gpu-probe); then
    printf '%s\n' "$inventory" >&2
    node=$(printf '%s\n' "$inventory" | awk '/^OPENFLIP_GPU_NODE_OK \/dev\/dri\/renderD[0-9]+$/ {print $2; exit}')
    if [ -n "$node" ] && printf '%s\n' "$inventory" | grep -qx OPENFLIP_GPU_OK; then
        export OPENFLIP_WEB_RENDER_NODE="$node"
        if paint; then
            printf 'OPENFLIP_WEB_RENDER_NODE=%s\n' "$node"
            exit 0
        fi
        unset OPENFLIP_WEB_RENDER_NODE
    fi
fi
echo OPENFLIP_WPE_TRY_SOFTWARE >&2
paint || exit 1
echo '# OpenFlip software renderer'
