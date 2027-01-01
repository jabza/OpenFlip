"""Test WPE keypad dispatch with the pinned headers and a local event recorder."""
import os
from pathlib import Path
import subprocess
import tempfile

repo = Path(__file__).resolve().parents[2]
work = Path(os.environ.get("WORK", "/mnt/wsl/openflip-build/work")).resolve()
revision = (repo / "webkit/revision").read_text().strip()
build = Path(os.environ.get("WPE_OUT", work / "build" / ("wpe-" + revision)))
source = "wpe-arm32-" + revision
platform = work / "webkit-src" / source / "Source/WebKit/WPEPlatform"
includes = work / "wpe-sdk/staging/usr"
tools = work / "tools/usr"

# Read the SDK headers only. Use the independent base ARM compiler, link no
# engine library and keep the executable and compiler scratch off the SDK.
with tempfile.TemporaryDirectory(prefix="web-keypad.", dir=work.parent) as scratch:
    binary = Path(scratch) / "keypad"
    subprocess.run([
        work / "rootfs/host/bin/arm-linux-gcc", "-std=c11", "-Os", "-Wall", "-Wextra", "-Werror",
        "-D_FILE_OFFSET_BITS=64", "-D_TIME_BITS=64", "-mcpu=cortex-a7", "-mthumb",
        "-mfpu=neon-vfpv4", "-mfloat-abi=hard", "-static",
        "-I", platform, "-I", build / "DerivedSources/WPEPlatform",
        "-isystem", includes / "include/glib-2.0", "-isystem", includes / "lib/glib-2.0/include",
        "-isystem", includes / "include", repo / "native/web/keypad.c", repo / "tests/web/keypad.c",
        "-o", binary,
    ], env=dict(os.environ, TMPDIR=scratch), check=True)
    triplet = subprocess.check_output(["gcc", "-dumpmachine"], text=True).strip()
    subprocess.run([tools / "bin/qemu-arm", "-cpu", "cortex-a7", binary],
                   env=dict(os.environ, LD_LIBRARY_PATH=str(tools / "lib" / triplet)),
                   timeout=15, check=True)
