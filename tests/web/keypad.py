"""Test the WPE events for keys, taps and text with real headers and a local event recorder.

Uses the pinned ARM SDK in WORK. On a PC with WPE WebKit 2.54 installed it uses that instead."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

repo = Path(__file__).resolve().parents[2]
work = Path(os.environ.get("WORK", "/mnt/wsl/openflip-build/work")).resolve()
revision = (repo / "webkit/revision").read_text().strip()
build = Path(os.environ.get("WPE_OUT", work / "build" / ("wpe-" + revision)))
platform = work / "webkit-src" / ("wpe-arm32-" + revision) / "Source/WebKit/WPEPlatform"
includes = work / "wpe-sdk/staging/usr"
tools = work / "tools/usr"
compiler = work / "rootfs/host/bin/arm-linux-gcc"
common = ["-std=c11", "-Os", "-Wall", "-Wextra", "-Werror", "-D_FILE_OFFSET_BITS=64"]
sources = [repo / "native/web/keypad.c", repo / "tests/web/keypad.c"]

# Read the headers only and link no engine library. Keep the executable and
# compiler scratch off the SDK.
with tempfile.TemporaryDirectory(prefix="web-keypad.", dir=work.parent if compiler.exists() else None) as scratch:
    binary, env = Path(scratch) / "keypad", dict(os.environ, TMPDIR=scratch)
    if compiler.exists():
        subprocess.run([
            compiler, *common, "-D_TIME_BITS=64", "-mcpu=cortex-a7", "-mthumb",
            "-mfpu=neon-vfpv4", "-mfloat-abi=hard", "-static",
            "-I", platform, "-I", build / "DerivedSources/WPEPlatform",
            "-isystem", includes / "include/glib-2.0", "-isystem", includes / "lib/glib-2.0/include",
            "-isystem", includes / "include", *sources, "-o", binary,
        ], env=env, check=True)
        triplet = subprocess.check_output(["gcc", "-dumpmachine"], text=True).strip()
        env["LD_LIBRARY_PATH"] = str(tools / "lib" / triplet)
        command = [tools / "bin/qemu-arm", "-cpu", "cortex-a7", binary]
    else:
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "wpe-platform-2.0"], text=True))
        glib = shlex.split(subprocess.check_output(["pkg-config", "--libs", "glib-2.0"], text=True))
        subprocess.run(["cc", *common, *flags, *sources, *glib, "-o", binary], env=env, check=True)
        command = [binary]
    subprocess.run(command, env=env, timeout=15, check=True)
