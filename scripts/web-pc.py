"""Build the browser host for this PC and serve it to the PC shell, one page at a time.

    python3 scripts/web-pc.py /tmp/web.sock
    make pc
    .../openflip-shell --keys web=/tmp/web.sock tool=uber ok +5000 =uber

Needs Linux with WPE WebKit 2.54 and its headers, such as libwpewebkit-2.0-dev in Debian sid,
and a user other than root. Sites see a phone, and each tool keeps its cookies under WORK, so
delete $WORK/web-pc after signing in anywhere. Never commit a picture of a signed-in page.
"""
import json
import os
from pathlib import Path
import shlex
import socket
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
OUT = Path(os.environ.get("WORK", Path.home() / ".cache/openflip")) / "web-pc"
PACKAGES = ["wpe-webkit-2.0", "wpe-platform-2.0", "wpe-platform-headless-2.0", "libsystemd"]


def build():
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / "web-tools.h").write_bytes(subprocess.check_output([sys.executable, "-B", "scripts/web-tools-header.py"], cwd=ROOT))
    form = (ROOT / "tests/web/host-form.html").read_text(encoding="utf-8")
    (OUT / "host-form.h").write_text(json.dumps(form) + "\n")
    flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", *PACKAGES], text=True))
    subprocess.run(["cc", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-DOPENFLIP_PLAYBACK", f"-I{OUT}",
                    *(ROOT / "native/web" / name for name in ("tool-host.c", "keypad.c", "film.c")), *flags, "-lm",
                    "-o", OUT / "host"], check=True)
    (OUT / "plugins").mkdir(exist_ok=True)
    flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gstreamer-video-1.0"], text=True))
    subprocess.run(["cc", "-std=gnu11", "-O2", "-g", "-Wall", "-Wextra", "-shared", "-fPIC", ROOT / "native/web/film-sink.c", ROOT / "native/web/film-scale.c",
                    *flags, "-o", OUT / "plugins/libgstopenflipfilm.so"], check=True)
    (OUT / "blocker").mkdir(exist_ok=True)
    flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "wpe-web-process-extension-2.0"], text=True))
    subprocess.run(["cc", "-std=c11", "-O2", "-g", "-Wall", "-Wextra", "-shared", "-fPIC", ROOT / "native/web/blocker.c",
                    *flags, "-o", OUT / "blocker/blocker.so"], check=True)
    subprocess.run([sys.executable, "-B", ROOT / "scripts/web-blocklist.py", OUT / "blocker/blocklist"], check=True)


def serve(path):
    env = {key: os.environ[key] for key in ("PATH", "LANG", "http_proxy", "https_proxy", "no_proxy") if key in os.environ}
    # The same variables that the systemd unit sets on the phone.
    for name, folder in (("HOME", "run"), ("XDG_RUNTIME_DIR", "run"), ("STATE_DIRECTORY", "state"), ("CACHE_DIRECTORY", "cache")):
        (OUT / folder).mkdir(mode=0o700, exist_ok=True)
        env[name] = str(OUT / folder)
    env["OPENFLIP_WEB_BLOCKER"] = str(OUT / "blocker")
    env["GST_PLUGIN_PATH_1_0"] = str(OUT / "plugins")
    Path(path).unlink(missing_ok=True)
    with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as listener:
        listener.bind(path)
        listener.listen(1)
        print("Ready on", path, flush=True)
        while True:
            peer, _ = listener.accept()
            with peer:
                # One picture is one packet of 150 KB.
                peer.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 1 << 20)
                host = subprocess.Popen([OUT / "host"], stdin=peer, env=env)
            print("The host ended with", host.wait(), flush=True)


if __name__ == "__main__":
    if len(sys.argv) != 2 or not os.geteuid():
        sys.exit(__doc__)
    try:
        build()
        serve(sys.argv[1])
    except KeyboardInterrupt:
        pass
