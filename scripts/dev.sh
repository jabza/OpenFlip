#!/usr/bin/env bash
# Optional WSL convenience wrapper. Keep Windows executables out of Buildroot's PATH.
set -euo pipefail
cd "$(dirname "$0")/.."
export WORK=${WORK:-"$HOME/.cache/openflip"}
if [[ -n ${WSL_DISTRO_NAME:-} ]]; then
    node_path=$(command -v node || true)
    export PATH=/usr/local/bin:/usr/bin:/bin
    if [[ "$node_path" == /home/*/bin/node ]]; then export PATH="${node_path%/*}:$PATH"; fi
fi
# Some development hosts keep Ubuntu build dependencies in a private prefix.
prefix="$WORK/tools/usr"
if [[ -x "$prefix/bin/m4" ]]; then
    export PATH="$prefix/bin:$PATH"
    export M4="$prefix/bin/m4" BISON_PKGDATADIR="$prefix/share/bison"
    triplet=$(gcc -dumpmachine)
    export LD_LIBRARY_PATH="$prefix/lib/$triplet${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    export HOSTCFLAGS="-I$prefix/include -I$prefix/include/$triplet ${HOSTCFLAGS:-}"
    export HOSTLDFLAGS="-L$prefix/lib/$triplet ${HOSTLDFLAGS:-}"
fi
exec make "$@"
