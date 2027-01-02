"""Build the phone's screens for the browser and serve them.

    pip install ziglang
    python scripts/simulator.py            build, then http://127.0.0.1:2720
    python scripts/simulator.py --page F   write one self-contained page to F

Runs on Windows, macOS and Linux. Only changed files are compiled again.
"""
import argparse
import base64
from concurrent.futures import ThreadPoolExecutor
import functools
import hashlib
import http.server
import io
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parent.parent
WORK = Path(os.environ.get("WORK", Path.home() / ".cache/openflip"))
LVGL = WORK / "lvgl-9.4.0"
OUT = WORK / "simulator"
FLAGS = ["-target", "wasm32-wasi", "-mexec-model=reactor", "-std=c11", "-Os", "-Wall", "-Wextra", "-Werror",
         "-DLV_CONF_INCLUDE_SIMPLE", "-DLV_LVGL_H_INCLUDE_SIMPLE", "-DOPENFLIP_NO_SYSTEM_BUS",
         f"-I{LVGL}", f"-I{OUT}", f"-I{ROOT / 'native'}"]
# wasi-libc knows no time zones. simulator/phone.c asks the browser instead.
OWN = ["-Dlocaltime_r=phone_localtime_r", "-Dmktime=phone_mktime"]
CC = [sys.executable, "-m", "ziglang", "cc"]


def fetch():
    """The same archive and checksum as the phone's build."""
    if (LVGL / "lvgl.h").exists():
        return
    fetch_sh = (ROOT / "scripts/fetch.sh").read_text(encoding="utf-8")
    url, digest = re.search(r"url=(\S+/lvgl/\S+)\s+hash=(\w{64})", fetch_sh).groups()
    print(f"Downloading {url}")
    with urllib.request.urlopen(url) as answer:
        data = answer.read()
    if hashlib.sha256(data).hexdigest() != digest:
        raise SystemExit("The LVGL archive has the wrong checksum.")
    WORK.mkdir(parents=True, exist_ok=True)
    with tarfile.open(fileobj=io.BytesIO(data)) as archive:
        archive.extractall(WORK, filter="data")


def compile_one(source):
    folder = OUT / ("lvgl" if LVGL in source.parents else "phone")
    target = folder / (str(source.relative_to(LVGL if folder.name == "lvgl" else ROOT)).replace(os.sep, "-") + ".o")
    stamp = target.with_suffix(".d")
    if target.exists() and stamp.exists():
        names = re.sub(r"\\\r?\n", " ", stamp.read_text()).split(": ", 1)[1]
        files = [Path(n.replace("\\ ", " ")) for n in re.split(r"(?<!\\)\s+", names.strip())]
        if all(f.exists() and f.stat().st_mtime <= target.stat().st_mtime for f in files):
            return target
    target.parent.mkdir(parents=True, exist_ok=True)
    own = ["-w"] if folder.name == "lvgl" else OWN
    done = subprocess.run([*CC, *FLAGS, *own, "-MMD", "-MF", str(stamp), "-c", str(source), "-o", str(target)],
                          capture_output=True, text=True)
    if done.returncode:
        target.unlink(missing_ok=True)
        raise SystemExit(done.stderr)
    return target


def build():
    fetch()
    OUT.mkdir(parents=True, exist_ok=True)
    flags = OUT / "flags.txt"
    if not flags.exists() or flags.read_text() != repr([FLAGS, OWN]):
        for old in OUT.rglob("*.o"):
            old.unlink()
        flags.write_text(repr([FLAGS, OWN]))
    header = subprocess.run([sys.executable, "scripts/web-tools-header.py"], cwd=ROOT, check=True,
                            capture_output=True, text=True).stdout
    path = OUT / "web-tools.h"
    if not path.exists() or path.read_text() != header:
        path.write_text(header)
    native = ROOT / "native"
    # Devices, processes and sockets stay on the phone. So do the tests.
    skip = re.compile(r"^(shell|handset|cover|.*-test|platform|platform-alert|wifi-.*)\.c$")
    sources = [p for p in native.glob("*.c") if not skip.match(p.name)]
    for folder in ("tools", "ui", "phone", "talk", "hue", "find", "mail", "media", "spotify", "web", "device", "update"):
        sources += [p for p in (native / folder).glob("*.c") if folder in ("tools", "ui") or p.name in ("app.c", "fake.c", "kind.c", "label.c", "lines.c", "match.c", "play-fake.c", "talk.c")]
    sources += [ROOT / "simulator/phone.c", *(LVGL / "src").rglob("*.c")]
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        objects = list(pool.map(compile_one, sources))
    listing = OUT / "objects.txt"
    listing.write_text("\n".join(f'"{o.as_posix()}"' for o in objects))
    wasm = OUT / "phone.wasm"
    if not wasm.exists() or any(o.stat().st_mtime > wasm.stat().st_mtime for o in objects):
        subprocess.run([*CC, "-target", "wasm32-wasi", "-mexec-model=reactor", "-Os", "-s", f"@{listing}", "-Wl,--gc-sections",
                        "-o", str(wasm)], check=True)
    print(f"{wasm} {wasm.stat().st_size // 1024} KB")
    return wasm


def single(wasm, target):
    html = (ROOT / "simulator/index.html").read_text(encoding="utf-8")
    for name in re.findall(r'<link rel="stylesheet" href="([^"]+)">', html):
        css = (ROOT / "simulator" / name).read_text(encoding="utf-8")
        html = html.replace(f'<link rel="stylesheet" href="{name}">', f"<style>\n{css}</style>")
    data = base64.b64encode(wasm.read_bytes()).decode()
    for name in re.findall(r'<script defer src="([^"]+)"></script>', html):
        js = (ROOT / "simulator" / name).read_text(encoding="utf-8").replace("</script", "<\\/script")
        html = html.replace(f'<script defer src="{name}"></script>', "")
        html = html.replace("</body>", f"<script>{js}</script>\n</body>")
    html = html.replace("</head>", f"<script>window.OPENFLIP_WASM={json.dumps(data)}</script>\n</head>")
    Path(target).write_text(html, encoding="utf-8", newline="\n")
    print(target)


def serve(wasm, port):
    class Handler(http.server.SimpleHTTPRequestHandler):
        def do_GET(self):
            if self.path.split("?")[0] == "/phone.wasm":
                body = wasm.read_bytes()
                self.send_response(200)
                self.send_header("Content-Type", "application/wasm")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
            else:
                super().do_GET()

        def end_headers(self):
            self.send_header("Cache-Control", "no-store")
            super().end_headers()

        def log_message(self, *args):
            pass

    handler = functools.partial(Handler, directory=str(ROOT / "simulator"))
    with http.server.ThreadingHTTPServer(("127.0.0.1", port), handler) as server:
        print(f"http://127.0.0.1:{port}")
        server.serve_forever()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--page", help="write one self-contained page and stop")
    parser.add_argument("--build", action="store_true", help="build and stop")
    parser.add_argument("--port", type=int, default=2720)
    args = parser.parse_args()
    module = build()
    if args.page:
        single(module, args.page)
    elif not args.build:
        serve(module, args.port)
