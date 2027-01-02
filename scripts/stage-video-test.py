#!/usr/bin/env python3
"""Stage and exercise only the silent ARM VP8 decoder test in a private RAM root."""
import argparse
import os
from pathlib import Path
import runpy
import shlex
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
audit = runpy.run_path(str(ROOT / "scripts/web-runtime-audit.py"))
elf, target_file = audit["elf"], audit["target_file"]
LIB = "usr/lib/openflip-video"
BIN = "usr/bin/openflip-video-test"
EXPECTED = "OPENFLIP_ARM_VIDEO_OK vp8dec 240x144 encoded=12 verified=12"


def compile_test(sdk, tmp):
    tools = sdk / "host/bin"
    output = tmp / "video"
    env = dict(os.environ, TMPDIR=str(tmp), CCACHE_DISABLE="1")
    flags = subprocess.check_output([tools / "pkg-config", "--cflags", "--libs",
                                     "gstreamer-video-1.0", "gstreamer-app-1.0"],
                                    text=True, env=env)
    subprocess.run([tools / "arm-linux-gcc", "-std=c11", "-Os", "-Wall", "-Wextra", "-Werror",
                    "-D_FILE_OFFSET_BITS=64", ROOT / "tests/web/arm-video-decode.c",
                    *shlex.split(flags), "-o", output], env=env, check=True)
    return output.read_bytes()


def stage(sdk, root, binary):
    if root == Path("/") or root.is_relative_to(sdk) or sdk.is_relative_to(root):
        raise ValueError("expected private RAM staging root")
    for folder in ("usr/bin", "usr/lib"):
        path = root / folder
        if path.resolve() != path or not path.is_dir():
            raise ValueError("missing or redirected " + folder)
    if os.path.lexists(root / BIN) or os.path.lexists(root / LIB):
        raise ValueError("video test destination already occupied")
    target_file(root, audit["LOADER"])
    plan = {BIN: binary}
    todo = elf(binary, True)
    for plugin in ("libgstapp.so", "libgstcoreelements.so", "libgstvpx.so", "libgstlibav.so"):
        data = target_file(sdk / "target", "usr/lib/gstreamer-1.0/" + plugin).read_bytes()
        todo.extend(elf(data, False))
        plan[LIB + "/plugins/" + plugin] = data
    seen = set()
    while todo:
        name = todo.pop()
        if name in seen:
            continue
        seen.add(name)
        for folder in ("lib", "usr/lib"):
            if os.path.lexists(root / folder / name):
                path = target_file(root, folder + "/" + name)
                if not path.stat().st_mode & 4:
                    raise ValueError("unreadable library " + name)
                data = path.read_bytes()
                break
        else:
            if name in ("libc.so.6", "ld-linux-armhf.so.3", "libm.so.6"):
                raise ValueError("missing base library " + name)
            data = target_file(sdk / "target", "usr/lib/" + name).read_bytes()
            plan[LIB + "/" + name] = data
        todo.extend(elf(data, False, name))
    for name, data in plan.items():
        path = root / name
        path.parent.mkdir(exist_ok=True, parents=True)
        with path.open("xb") as out:
            out.write(data)
        path.chmod(0o755 if name == BIN else 0o644)
    for sub in (LIB, LIB + "/plugins"):
        (root / sub).chmod(0o755)
    return len(plan), sum(map(len, plan.values()))


def verify(root, sdk, tmp):
    prefix = sdk.parent / "tools/usr"
    emulator = shutil.which("qemu-arm") or prefix / "bin/qemu-arm"
    # QEMU's -L prefixes library lookups but not every directory scan.
    env = dict(HOME="/nonexistent", GST_REGISTRY_FORK="no", GST_REGISTRY_1_0=str(tmp / "registry.bin"),
               GST_PLUGIN_SYSTEM_PATH_1_0=str(root / LIB / "plugins"), GST_PLUGIN_PATH_1_0="",
               LD_LIBRARY_PATH=os.environ.get("LD_LIBRARY_PATH", str(prefix / "lib/x86_64-linux-gnu")))
    output = subprocess.check_output([emulator, "-cpu", "cortex-a7", "-L", root,
                                      "-E", "LD_LIBRARY_PATH=/" + LIB, root / BIN],
                                     env=env, cwd=tmp, timeout=30, text=True)
    if output.strip() != EXPECTED:
        raise ValueError("unexpected video test result: " + output.strip())
    print(output.strip())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, required=True)
    parser.add_argument("--root", type=Path, required=True)
    args = parser.parse_args()
    sdk, root = args.sdk.resolve(strict=True), args.root.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="openflip-video-stage-") as scratch:
        tmp = Path(scratch)
        count, size = stage(sdk, root, compile_test(sdk, tmp))
        verify(root, sdk, tmp)
        print(f"OPENFLIP_VIDEO_STAGED files={count} bytes={size}")


if __name__ == "__main__":
    main()
