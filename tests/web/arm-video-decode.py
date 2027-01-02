#!/usr/bin/env python3
"""Cross-compile silent VP8 and H.264 tests and run them under qemu-arm, offline."""
import argparse
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile


def h264_frame(index):
    """Generate an Annex B access unit with one baseline I_PCM IDR picture."""
    def ue(n):
        code = f"{n + 1:b}"
        return "0" * (len(code) - 1) + code

    def align(bits):
        bits += "0" * (-len(bits) % 8)
        return int(bits, 2).to_bytes(len(bits) // 8, "big")

    def nal(header, payload):
        out = bytearray([0, 0, 0, 1, header])
        # Escape potential start codes in the raw byte sequence payload.
        for b in payload:
            if b <= 3 and out[-1] == out[-2] == 0:
                out.append(3)
            out.append(b)
        return out

    # 15 x 9 macroblocks, progressive, 4:2:0, picture order count type 2.
    sps = bytes([66, 0xc0, 30]) + align(ue(0) + ue(0) + ue(2) + ue(1) + "0" +
                                       ue(14) + ue(8) + "1100" + "1")
    # CAVLC, single slice group, no weighted prediction or quantizer offsets.
    pps = align(ue(0) * 2 + "00" + ue(0) * 3 + "000" + "111" + "000" + "1")
    header = ue(0) + ue(2) + ue(0) + "0000" + ue(index % 2) + "00" + "1"
    pcm = ue(25)
    payload = bytearray()
    colours = [(81, 90, 240), (145, 54, 34), (41, 240, 110), (235, 128, 128)]
    for block in range(15 * 9):
        x = (block % 15) * 16 + 8
        y, u, v = colours[(x // 60 + index) % 4]
        payload.extend(align((header if not block else "") + pcm))
        payload.extend(bytes([y]) * 256 + bytes([u]) * 64 + bytes([v]) * 64)
    payload.append(0x80)
    return nal(0x67, sps) + nal(0x68, pps) + nal(0x65, payload)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--h264", action="store_true",
                        help="decode generated H.264 baseline I_PCM pictures instead of VP8")
    args = parser.parse_args()
    work = Path(os.environ.get("WORK", Path.home() / ".cache/openflip")).resolve()
    sdk = work / "wpe-sdk-playback"
    tools, root = sdk / "host/bin", sdk / "target"
    emulator = work / "tools/usr/bin/qemu-arm"
    if not emulator.is_file():
        emulator = shutil.which("qemu-arm")
        if not emulator:
            raise SystemExit("qemu-arm is required")
    with tempfile.TemporaryDirectory(prefix="openflip-arm-video-") as scratch:
        tmp = Path(scratch)
        binary = tmp / "video"
        env = dict(os.environ, TMPDIR=scratch, CCACHE_DISABLE="1")
        flags = subprocess.check_output([tools / "pkg-config", "--cflags", "--libs",
                                         "gstreamer-video-1.0", "gstreamer-app-1.0"],
                                        text=True, env=env)
        options = ["-DOPENFLIP_TEST_H264"] if args.h264 else []
        subprocess.run([tools / "arm-linux-gcc", "-std=c11", "-Os", "-Wall", "-Wextra", "-Werror",
                        "-D_FILE_OFFSET_BITS=64", *options, Path(__file__).resolve().with_suffix(".c"),
                        *shlex.split(flags), "-o", binary], env=env, check=True)
        if args.h264:
            for index in range(12):
                (tmp / f"h264-{index}.au").write_bytes(h264_frame(index))
        # Restrict discovery to the ARM plugins below. Keep the registry
        # in scratch space and never launch the target's plugin scanner.
        plugins = tmp / "plugins"
        plugins.mkdir()
        codecs = ("videoparsersbad", "libav") if args.h264 else ("vpx", "libav")
        for plugin in ("app", "coreelements", *codecs):
            shutil.copyfile(root / "usr/lib/gstreamer-1.0" / f"libgst{plugin}.so",
                            plugins / f"libgst{plugin}.so")
        guest = dict(HOME=scratch, TMPDIR=scratch, XDG_CACHE_HOME=scratch, LC_ALL="C",
                     GST_PLUGIN_SYSTEM_PATH_1_0="", GST_PLUGIN_PATH_1_0=str(plugins),
                     GST_REGISTRY_FORK="no", GST_REGISTRY_1_0=str(tmp / "registry.bin"))
        host = work / "tools/usr/lib/x86_64-linux-gnu"
        if host.is_dir():
            guest["LD_LIBRARY_PATH"] = str(host)
        subprocess.run([emulator, "-cpu", "cortex-a7", "-L", root, "-U", "LD_LIBRARY_PATH",
                        binary], env=guest, cwd=tmp, timeout=30, check=True)


if __name__ == "__main__":
    main()
