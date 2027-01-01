#!/usr/bin/env bash
# Test process selection and recovery with fixtures. Never use a real device.
set -euo pipefail
scratch=$(mktemp -d)
trap 'rm -f -- "$scratch/openflip-gpu-probe" "$scratch/openflip-web-smoke" "$scratch/calls"; rmdir "$scratch"' EXIT
export PATH="$scratch:$PATH" CALLS="$scratch/calls"
cat > "$scratch/openflip-gpu-probe" <<'SH'
#!/bin/sh
case "$CASE" in
    missing|broken) exit 2 ;;
    primary) echo OPENFLIP_GPU_NODE_OK /dev/dri/card0 ;;
    *) echo OPENFLIP_GPU_NODE_OK /dev/dri/renderD131 ;;
esac
echo OPENFLIP_GPU_OK
SH
cat > "$scratch/openflip-web-smoke" <<'SH'
#!/bin/sh
echo "${OPENFLIP_WEB_RENDER_NODE:-cpu}" >> "$CALLS"
case "$CASE" in
    broken) exit 1 ;;
    fail) [ -z "${OPENFLIP_WEB_RENDER_NODE:-}" ] || exit 1 ;;
    gpu) echo OPENFLIP_WPE_DMABUF_OK ;;
esac
echo OPENFLIP_WPE_PAINT_OK
echo OPENFLIP_WPE_HOST_OK
SH
chmod +x "$scratch/openflip-gpu-probe" "$scratch/openflip-web-smoke"
for mode in gpu fail silent missing primary broken; do
    : > "$CALLS"
    status=0
    result=$(CASE="$mode" OPENFLIP_WEB_RENDER_NODE=stale sh native/web/renderer-trial.sh 2>/dev/null) || status=$?
    calls=$(<"$CALLS")
    case "$mode" in
        gpu)
            [[ $status == 0 && $result == OPENFLIP_WEB_RENDER_NODE=/dev/dri/renderD131 && $calls == /dev/dri/renderD131 ]] ;;
        fail|silent)
            [[ $status == 0 && $result == '# OpenFlip software renderer' && $calls == $'/dev/dri/renderD131\ncpu' ]] ;;
        missing|primary)
            [[ $status == 0 && $result == '# OpenFlip software renderer' && $calls == cpu ]] ;;
        broken)
            [[ $status == 1 && -z $result && $calls == cpu ]] ;;
    esac
done
echo OPENFLIP_RENDERER_RECOVERY_TEST_OK
