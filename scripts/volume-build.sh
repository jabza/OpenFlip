#!/usr/bin/env bash
# Keep build products and the toolchain on Linux ext4.
# Only the build host writes to this generated source tree.
set -euo pipefail
cd "$(dirname "$0")/.."
repo=$PWD
volume=/mnt/wsl/openflip-build
bash scripts/check-build-volume.sh
export WORK="$volume/work"
target=${1:-prepare}
# The WPE SDK owns a separate Buildroot O= and a stable source snapshot.
# Its long dependency builds must not block quick edits to the phone shell.
lane=project
case "$target" in
    wpe|wpe-configure|wpe-sdk|wpe-sdk-config|wpe-runtime-base)
        lane=project-web
        export JOBS=${JOBS:-$(( ($(nproc) + 1) / 2 ))}
        ;;
esac
stage="$volume/$lane"
mkdir -p "$WORK" "$stage" "$volume/logs"
[[ $(realpath "$stage") == "$stage" && $(realpath "$WORK") == "$WORK" ]]
lock="$volume/build.lock"
if [[ $lane == project-web ]]; then lock="$volume/web.lock"; fi
exec 9>"$lock"
flock -n 9 || { echo 'Another volume build is active' >&2; exit 1; }
# Mirror only build inputs from Git's non-ignored file list. No backups,
# signing material, .git, generated images or user files enter this tree.
python3 - "$stage" <<'PY'
from pathlib import Path
import os, subprocess, sys, tempfile
stage = Path(sys.argv[1])
stamp = stage / ".openflip-managed"
if not stamp.exists():
    if any(stage.iterdir()):
        raise SystemExit("Refusing a nonempty unmanaged stage")
    stamp.write_text("OpenFlip build staging 1\n")
if stamp.is_symlink() or stamp.read_text() != "OpenFlip build staging 1\n":
    raise SystemExit("Unexpected staging marker")
inputs = ["Makefile", "Config.in", "external.mk", "external.desc", "board",
          "configs", "native", "scripts", "simulator", "tests", "webkit", "package"]
paths = subprocess.check_output(["git","ls-files","--cached","--others","--exclude-standard","-z",
                                 "--", *inputs]).split(b"\0")
names = set()
for entry in filter(None, paths):
    path = Path(os.fsdecode(entry))
    if not path.exists(): continue
    if path.is_symlink() or not path.is_file() or not path.resolve().is_relative_to(Path.cwd()):
        raise SystemExit("Unexpected build input")
    names.add(entry)
if b"Makefile" not in names or b"scripts/dev.sh" not in names:
    raise SystemExit("Missing build inputs")
subprocess.run(["rsync","-r","--checksum","--from0","--files-from=-","./",str(stage)+"/"],
               input=b"\0".join(sorted(names))+b"\0",check=True)
# Ignore stale, previously generated files by moving them out of the staging
# tree. Never modify the source checkout or follow a directory symlink.
retired_root = None
for root, dirs, files in os.walk(stage, followlinks=False):
    if Path(root) == stage:
        dirs[:] = [d for d in dirs if d in inputs]
        files = [f for f in files if f in inputs]
    for f in files:
        path = Path(root) / f
        rel = path.relative_to(stage)
        if path == stamp or os.fsencode(rel) in names: continue
        if not retired_root:
            retired_root = Path(tempfile.mkdtemp(dir=stage.parent, prefix="retired-"))
        retired = retired_root / rel
        retired.parent.mkdir(parents=True,exist_ok=True)
        path.rename(retired)
for path in stage.rglob("*.sh"):
    if not path.is_symlink(): path.chmod(0o755)
PY
cd "$stage"
if [[ $target == prepare ]]; then
    echo "OPENFLIP_VOLUME_OK  $WORK"
    exit 0
fi
[[ $target =~ ^[a-z][a-z-]+$ ]]
case "$target" in
    wpe|wpe-configure)
        if [[ ${WPE_PLAYBACK:-0} == 1 ]]; then
            export WPE_TOOLCHAIN="$WORK/wpe-sdk-playback/host/share/buildroot/toolchainfile.cmake"
        else
            export WPE_OUT="$WORK/build/wpe-$(<webkit/revision)"
            export WPE_TOOLCHAIN="${WPE_TOOLCHAIN:-$WORK/wpe-sdk/host/share/buildroot/toolchainfile.cmake}"
        fi
        [[ -f $WPE_TOOLCHAIN ]] || { echo 'Build the WPE SDK first' >&2; exit 1; }
        ;;
esac
# Cache expensive prerequisites for the fast phone/UI loop. A missing file,
# changed input or changed output forces the normal recipe. Always run the
# renderer, frame assertions, QEMU boot and boot-header checks for RAM images.
fingerprint() { sha256sum -- "$@" 2>/dev/null | sha256sum | cut -d' ' -f1; }
declare -a options=()
declare -a groups=()
sdk=(Makefile scripts/dev.sh scripts/check-config.py scripts/fetch.sh
     configs/openflip_defconfig native/lv_conf.h "$WORK/lvgl-9.4.0/CMakeLists.txt"
     "$WORK/rootfs/.config" "$WORK/rootfs/host/bin/arm-linux-gcc"
     "$WORK/rootfs/host/share/buildroot/toolchainfile.cmake" "$WORK/lvgl-arm/lib/liblvgl.a")
kernel=(Makefile scripts/parity-source.py scripts/check-config.py scripts/fetch.sh
        board/armv7/linux.config board/nokia-beatles/linux-6.18.fragment
        "$WORK/linux-6.18.71/Makefile" "$WORK/linux-6.18.71/drivers/power/supply/pm8916_lbc.c")
case "$target" in
    rootfs|frames|phone-parity|phone-cover) groups+=(sdk) ;;
esac
if [[ $target == phone-parity || $target == phone-cover ]]; then
    outdir="$WORK/kernel-beatles"
    if [[ $target == phone-cover ]]; then
        outdir+=-cover
        kernel+=(board/nokia-beatles/cover-6.18.fragment)
    fi
    kernel+=("$outdir/.config" "$outdir/arch/arm/boot/zImage" "$outdir/System.map"
             "$WORK/linux-beatles-6.18.71/drivers/power/supply/pm8916_lbc.c")
    groups+=(kernel)
fi
for group in "${groups[@]}"; do
    declare -n files="$group"
    stamp="$WORK/.volume-$group"
    goal=lvgl
    if [[ $group == kernel ]]; then stamp+="-$target"; goal=parity-kernel; fi
    if [[ ${2:-} != full && $target != rootfs && -f $stamp ]] &&
       hash=$(fingerprint "${files[@]}") && [[ $hash == "$(<"$stamp")" ]]; then
        options+=(-o "$goal")
        echo "Verified cached $goal"
    fi
done
bash scripts/dev.sh "${options[@]}" "$target"
for group in "${groups[@]}"; do
    declare -n files="$group"
    stamp="$WORK/.volume-$group"
    if [[ $group == kernel ]]; then stamp+="-$target"; fi
    fingerprint "${files[@]}" > "$stamp.tmp"
    mv "$stamp.tmp" "$stamp"
done
# Export finished products only. USB operations remain a separate decision.
case "$target" in
    phone-*)
        variant=${target#phone-}
        if [[ $variant == firmware-copy ]]; then variant=firmware; fi
        input=out/nokia-beatles/"$variant"
        (cd "$input"; sha256sum --check --quiet SHA256SUMS)
        mkdir -p "$repo/$input"
        rsync -rt --checksum "$input/" "$repo/$input/"
        (cd "$repo/$input"; sha256sum --check --quiet SHA256SUMS)
        ;;
    frames) mkdir -p "$repo/out/frames"; rsync -rt --checksum out/frames/ "$repo/out/frames/" ;;
esac
