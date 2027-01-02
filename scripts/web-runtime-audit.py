#!/usr/bin/env python3
"""Check an offline OpenFlip ARM root for the pinned WPE runtime. Never run target code."""
import argparse
from collections import deque
from mmap import ACCESS_READ, mmap
import os
from pathlib import Path, PurePosixPath
import re
import stat
from struct import unpack_from

LOADER = "/lib/ld-linux-armhf.so.3"
ENGINE = "libWPEWebKit-2.0.so.1"
BASE_HELPERS = (
    "/usr/bin/bwrap",
    "/usr/bin/xdg-dbus-proxy",
)
HELPERS = BASE_HELPERS + (
    "/usr/libexec/wpe-webkit-2.0/WPEWebProcess",
    "/usr/libexec/wpe-webkit-2.0/WPENetworkProcess",
    "/usr/libexec/wpe-webkit-2.0/WPEGPUProcess",
)
BASE_MODULES = ("/usr/lib/gio/modules/libgiognutls.so",)
CERTIFICATES = "/etc/ssl/certs/ca-certificates.crt"
# Dynamic factories are invisible to a DT_NEEDED walk of the engine. Share
# this allowlist with staging and the ARM test. No network plugin. video4linux2 is for the
# video chip. It could open cameras too, but they belong to a group that pages aren't in.
PLAYBACK_PLUGINS = (
    "coreelements", "app", "playback", "typefindfunctions", "autodetect",
    "videoconvertscale", "videoparsersbad", "video4linux2", "libav", "isomp4", "matroska",
    "audioparsers", "id3demux", "icydemux", "audioconvert", "audioresample", "audiomixer", "volume",
    "opus", "opusparse", "alsa",
)
PLAYBACK_MODULES = tuple(f"/usr/lib/gstreamer-1.0/libgst{name}.so" for name in PLAYBACK_PLUGINS)
# Ours, made by web-host-check.py --film: films go past the page to the host.
HOST = "/usr/bin/openflip-web-host"
FILM_PLUGIN = "/usr/lib/gstreamer-1.0/libgstopenflipfilm.so"
# And by --blocker: it drops ads and trackers, as its table says.
BLOCKER = "/usr/lib/openflip-web/blocker.so"
BLOCKER_TABLE = "/usr/lib/openflip-web/blocklist"
PLAYBACK_DATA = ("/usr/share/alsa/alsa.conf", "/usr/share/alsa/pcm/default.conf")
MODULES = (
    "/usr/lib/" + ENGINE,
    "/usr/lib/wpe-webkit-2.0/injected-bundle/libWPEInjectedBundle.so",
) + BASE_MODULES
DATA = (
    "/etc/fonts/fonts.conf",
    "/usr/share/fonts/dejavu/DejaVuSans.ttf",
    CERTIFICATES,
    "/usr/share/X11/xkb/rules/evdev",
    "/usr/share/X11/xkb/keycodes/evdev",
    "/usr/share/X11/xkb/types/complete",
    "/usr/share/X11/xkb/compat/complete",
    "/usr/share/X11/xkb/symbols/pc",
    "/usr/share/X11/xkb/symbols/us",
)


def target_file(root, name):
    """Resolve links one component at a time. Absolute symlinks start at the target root."""
    todo = deque(name.split("/"))
    path = root
    links = 0
    while todo:
        part = todo.popleft()
        if part in ("", "."):
            continue
        if part == "..":
            if path == root:
                raise ValueError("link escapes target")
            path = path.parent
            continue
        candidate = path / part
        mode = candidate.lstat().st_mode
        if stat.S_ISLNK(mode):
            links += 1
            if links > 40:
                raise ValueError("symlink loop or chain too long")
            link = os.readlink(candidate)
            if link.startswith("/"):
                path = root
            todo.extendleft(reversed(link.split("/")))
            continue
        if todo and (not stat.S_ISDIR(mode) or not mode & stat.S_IXOTH):
            raise ValueError("directory is not traversable by an unprivileged user")
        path = candidate
    if not stat.S_ISREG(path.lstat().st_mode):
        raise ValueError("expected a regular file")
    if path.is_relative_to(root / "usr/local"):
        raise ValueError("unexpected /usr/local installation")
    return path


def elf(image, executable, expected_soname=None):
    """Read ELF32 program headers, including section-stripped images, without ldd."""
    if len(image) < 52 or image[:7] != b"\x7fELF\x01\x01\x01":
        raise ValueError("expected little-endian ELF32")
    kind, machine, _, entry, offset, _, flags, _, stride, count = unpack_from("<HHIIIIIHHH", image, 16)
    if machine != 40 or (flags & 0xff000600) != 0x05000400:
        raise ValueError("expected ARM EABI5 hard-float")
    if kind not in ((2, 3) if executable else (3,)) or stride != 32 or offset + count * stride > len(image):
        raise ValueError("invalid ELF type or program headers")
    loads = []
    interp = dynamic = None
    for i in range(count):
        tag, start, va, _, size, _, perms, _ = unpack_from("<8I", image, offset + i * stride)
        if start + size > len(image):
            raise ValueError("truncated ELF segment")
        if tag == 1:  # PT_LOAD
            loads.append((start, va, size, perms))
        elif tag == 2:  # PT_DYNAMIC
            if dynamic or size % 8:
                raise ValueError("invalid dynamic segment")
            dynamic = (start, size)
        elif tag == 3:  # PT_INTERP
            if interp or size != len(LOADER) + 1 or image[start:start+size] != LOADER.encode() + b"\0":
                raise ValueError("unexpected ARM interpreter")
            interp = LOADER
    if executable and (not interp or not any(p & 1 and v <= entry < v + n for _, v, n, p in loads)):
        raise ValueError("missing interpreter or executable entry point")
    if not dynamic or not any(p & 1 for _, _, _, p in loads):
        raise ValueError("missing dynamic or executable segment")
    start, size = dynamic
    needed = []
    paths = []
    strings = length = soname = None
    for pos in range(start, start + size, 8):
        tag, value = unpack_from("<II", image, pos)
        if tag == 0:
            break
        if tag == 1:
            needed.append(value)
        elif tag == 5:
            strings = value
        elif tag == 10:
            length = value
        elif tag == 14:
            soname = value
        elif tag in (15, 29):
            paths.append(value)
    else:
        raise ValueError("unterminated dynamic segment")
    if strings is None or not length:
        raise ValueError("missing dynamic string table")
    for start, va, size, _ in loads:
        if va <= strings and strings + length <= va + size:
            table = start + strings - va
            break
    else:
        raise ValueError("dynamic string table outside load segments")
    # Buildroot can leave an empty RUNPATH after removing build directories.
    if any(index >= length or image[table + index] for index in paths):
        raise ValueError("RPATH/RUNPATH outside the supported library policy")
    if expected_soname:
        expected = expected_soname.encode("ascii") + b"\0"
        if (soname is None or soname + len(expected) > length
                or image[table+soname:table+soname+len(expected)] != expected):
            raise ValueError("expected DT_SONAME " + expected_soname)
    deps = []
    for index in needed:
        end = image.find(b"\0", table + index, min(table + length, table + index + 256))
        if end == -1 or not re.fullmatch(rb"[a-zA-Z0-9_+~-][a-zA-Z0-9_+.~-]*", image[table+index:end]):
            raise ValueError("invalid DT_NEEDED name")
        deps.append(image[table+index:end].decode("ascii"))
    return deps


def audit(root, host, playback=False):
    errors = set()
    sizes = {}
    helpers = BASE_HELPERS if host is None else (host, *HELPERS)
    modules = BASE_MODULES if host is None else MODULES
    if host == HOST:
        modules += (BLOCKER,)
    if playback:
        modules += PLAYBACK_MODULES + ((FILM_PLUGIN,) if host == HOST else ())
    pending = deque((name, True) for name in helpers)
    pending.extend((name, False) for name in (*modules, LOADER))
    visited = set()
    while pending:
        name, executable = pending.popleft()
        if name in visited:
            continue
        visited.add(name)
        try:
            path = target_file(root, name)
            info = path.stat()
            if not (info.st_mode & stat.S_IROTH):
                raise ValueError("not readable by an unprivileged user")
            if (executable or name == LOADER) and not (info.st_mode & stat.S_IXOTH):
                raise ValueError("not executable by an unprivileged user")
            with path.open("rb") as fp, mmap(fp.fileno(), 0, access=ACCESS_READ) as image:
                deps = elf(image, executable, ENGINE if name.endswith("/" + ENGINE) else None)
                if name == host and ENGINE not in deps:
                    raise ValueError("host lacks DT_NEEDED " + ENGINE)
                if playback and name == MODULES[0] and "libgstreamer-1.0.so.0" not in deps:
                    raise ValueError("playback engine lacks GStreamer")
                if name == MODULES[0] and any(image.find(p) >= 0 for p in (
                        b"/usr/local/libexec/wpe-webkit-", b"/usr/local/lib/wpe-webkit-")):
                    raise ValueError("engine embeds /usr/local helper paths")
                if "/libgnutls.so" in name and image.find(CERTIFICATES.encode()) < 0:
                    raise ValueError("doesn't read " + CERTIFICATES)
            sizes[(info.st_dev, info.st_ino)] = info.st_size
            for lib in deps:
                for directory in ("/lib/", "/usr/lib/"):
                    try:
                        target_file(root, directory + lib)
                    except FileNotFoundError:
                        continue
                    pending.append((directory + lib, False))
                    break
                else:
                    errors.add(f"{name}: missing DT_NEEDED {lib}")
        except FileNotFoundError:
            errors.add(f"{name}: missing or dangling link")
        except (ValueError, OSError) as error:
            errors.add(f"{name}: {error}")

    for name in DATA + (PLAYBACK_DATA if playback else ()) + ((BLOCKER_TABLE,) if host == HOST else ()):
        try:
            path = target_file(root, name)
            info = path.stat()
            if not (info.st_mode & stat.S_IROTH):
                raise ValueError("not readable by an unprivileged user")
            if not info.st_size:
                raise ValueError("empty data file")
            if name.endswith(".crt"):
                pem = path.read_bytes()
                if not (pem.startswith(b"-----BEGIN CERTIFICATE-----") and
                        pem.rstrip().endswith(b"-----END CERTIFICATE-----")):
                    raise ValueError("expected PEM bundle")
            if name.endswith(".ttf"):
                with path.open("rb") as fp:
                    if fp.read(4) != b"\x00\x01\x00\x00":
                        raise ValueError("expected TrueType font")
            sizes[(info.st_dev, info.st_ino)] = info.st_size
        except FileNotFoundError:
            errors.add(f"{name}: missing or dangling link")
        except (ValueError, OSError) as error:
            errors.add(f"{name}: {error}")
    return sorted(errors), sizes


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path, help="complete staged target root (Linux filesystem)")
    parser.add_argument("--playback", action="store_true", help="require GStreamer playback plugins and ALSA")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--base", action="store_true", help="check only the finalized Buildroot prerequisites")
    mode.add_argument("--host", default=HOST, help="installed WPE host path")
    args = parser.parse_args()
    root = args.root.resolve()
    if os.name != "posix" or not root.is_dir() or root == Path("/"):
        parser.error("specify a staged target directory under Linux or WSL")
    host = PurePosixPath(args.host)
    if ".." in host.parts or not any(host.is_relative_to(p) for p in ("/usr/bin", "/usr/libexec")):
        parser.error("--host must be under /usr/bin or /usr/libexec")
    errors, sizes = audit(root, None if args.base else str(host), args.playback)
    for error in errors:
        print("ERROR", error)
    status = "FAIL" if errors else "OK"
    profile = "RUNTIME_BASE" if args.base else "RUNTIME"
    print(f"OPENFLIP_WPE_{profile}_{status} files={len(sizes)} bytes={sum(sizes.values())} errors={len(errors)}")
    return int(bool(errors))


if __name__ == "__main__":
    raise SystemExit(main())
