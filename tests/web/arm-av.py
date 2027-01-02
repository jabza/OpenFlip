#!/usr/bin/env python3
"""Run the offline silent-output ARM A/V test and optionally stream the verified WebM."""
import argparse
import os
import runpy
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
PLUGINS = runpy.run_path(str(ROOT / "scripts/web-runtime-audit.py"))["PLAYBACK_PLUGINS"]
MODULES = ("gstreamer-app-1.0", "gstreamer-video-1.0", "gstreamer-audio-1.0")


def build(sdk, tmp, name):
    tools = sdk / "host/bin"
    env = dict(os.environ, TMPDIR=str(tmp), CCACHE_DISABLE="1")
    flags = subprocess.check_output([tools / "pkg-config", "--cflags", "--libs", *MODULES],
                                    text=True, env=env)
    binary = tmp / name
    subprocess.run([tools / "arm-linux-gcc", "-std=c11", "-Os", "-Wall", "-Wextra", "-Werror",
                    "-D_FILE_OFFSET_BITS=64", ROOT / "tests/web" / (name + ".c"),
                    *shlex.split(flags), "-o", binary], env=env, stdout=sys.stderr, check=True)
    return binary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--webm-stdout", action="store_true",
                        help="write the verified one-second clip to stdout and status to stderr")
    args = parser.parse_args()
    work = Path(os.environ.get("WORK", Path.home() / ".cache/openflip")).resolve()
    sdk = work / "wpe-sdk-playback"
    emulator = work / "tools/usr/bin/qemu-arm"
    if not emulator.is_file():
        emulator = shutil.which("qemu-arm")
        if not emulator:
            raise SystemExit("qemu-arm is required")
    with tempfile.TemporaryDirectory(prefix="openflip-arm-av-") as scratch:
        tmp = Path(scratch)
        binary = build(sdk, tmp, "arm-av")
        audio = build(sdk, tmp, "arm-audio")
        plugins = tmp / "plugins"
        plugins.mkdir()
        for name in (*PLUGINS, "vpx"):     # it makes the film, and the phone doesn't get it
            shutil.copyfile(sdk / "target/usr/lib/gstreamer-1.0" / f"libgst{name}.so",
                            plugins / f"libgst{name}.so")
        env = dict(HOME=scratch, TMPDIR=scratch, XDG_CACHE_HOME=scratch, LC_ALL="C",
                   GST_PLUGIN_SYSTEM_PATH_1_0=str(plugins), GST_PLUGIN_PATH_1_0="",
                   GST_REGISTRY_FORK="no", GST_REGISTRY_1_0=str(tmp / "registry.bin"))
        host = work / "tools/usr/lib/x86_64-linux-gnu"
        if host.is_dir():
            env["LD_LIBRARY_PATH"] = str(host)
        wrapper = [emulator, "-cpu", "cortex-a7", "-L", sdk / "target", "-U", "LD_LIBRARY_PATH"]
        env["ALSA_CONFIG_PATH"] = str(ROOT / "tests/web/alsa-null.conf")
        subprocess.run([*wrapper, audio], env=env, cwd=tmp, timeout=35, check=True,
                       stdout=sys.stderr if args.webm_stdout else None)
        command = [*wrapper, binary]
        if args.webm_stdout:
            command.append("--webm-stdout")
        result = subprocess.check_output(command, env=env, cwd=tmp, timeout=35)
        if args.webm_stdout and (not result.startswith(b"\x1a\x45\xdf\xa3") or
                                 not all(token in result for token in (b"webm", b"V_VP8", b"A_OPUS"))):
            raise SystemExit("unexpected WebM output")
        sys.stdout.buffer.write(result)


if __name__ == "__main__":
    main()
