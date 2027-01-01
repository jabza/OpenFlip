"""Stage a Wi-Fi client into a private WPE RAM tree. Never execute target code.

No firmware, credentials, config, shell links or service units are installed.
The DHCP caller must supply its own lease hook with udhcpc -s.
"""
import argparse
import os
from pathlib import Path
import re
import runpy
import subprocess
from tempfile import TemporaryDirectory

audit = runpy.run_path(str(Path(__file__).with_name("web-runtime-audit.py")))
target_file, elf = audit["target_file"], audit["elf"]
LOADER = Path(audit["LOADER"]).name
TOOLS = ("iw", "wpa_supplicant", "wpa_cli", "udhcpc")
NETLINK = {"libnl-3.so.200", "libnl-genl-3.so.200"}
SYSTEM = {LOADER, "libc.so.6", "libresolv.so.2"}


def clean_genl(data, connectivity, base):
    """Buildroot's package-only target predates the final RPATH cleanup."""
    tool = base.parent / "host/bin/patchelf"
    with TemporaryDirectory(prefix="openflip-libnl-") as tmp:
        copy = Path(tmp) / "libnl-genl-3.so.200"
        copy.write_bytes(data)
        path = subprocess.check_output([tool, "--print-rpath", copy], text=True).strip()
        if path:
            prefix = re.escape(str(connectivity.parent / "build"))
            if not re.fullmatch(prefix + r"/libnl-[0-9.]+/lib/\.libs", path):
                raise ValueError("unexpected libnl-genl build path")
            subprocess.run([tool, "--remove-rpath", copy], check=True)
        return copy.read_bytes()


def symbols(path):
    """Read versioned strong imports and externally visible definitions."""
    result = subprocess.run(["readelf", "-W", "--dyn-syms", path],
                            env=dict(os.environ, LC_ALL="C"), capture_output=True, text=True)
    imports, exports = set(), set()
    if result.returncode or result.stderr:
        raise ValueError(f"cannot read dynamic symbols for {path.name}")
    for row in result.stdout.splitlines():
        cols = row.split()
        if len(cols) < 8 or not cols[0].endswith(":") or cols[4] not in ("GLOBAL", "WEAK"):
            continue
        name = cols[7]
        if cols[6] == "UND":
            if cols[4] == "GLOBAL":
                imports.add(name)
        elif cols[5] in ("DEFAULT", "PROTECTED"):
            exports.add(name.replace("@@", "@"))
            if "@@" in name:
                exports.add(name.split("@@", 1)[0])
    if not imports and not exports:
        raise ValueError(f"missing dynamic symbols for {path.name}")
    return imports, exports


def stage(target, connectivity, base):
    if target.is_symlink():
        raise ValueError("expected a separate private staging root")
    target, connectivity, base = (p.resolve(strict=True) for p in (target, connectivity, base))
    if (target == Path("/") or any(target.is_relative_to(p) or p.is_relative_to(target)
                                   for p in (connectivity, base))):
        raise ValueError("expected a separate private staging root")
    for sub in ("usr/bin", "usr/lib", "lib"):
        directory = target / sub
        if directory.resolve(strict=True) != directory or not directory.is_dir():
            raise ValueError(f"unexpected staging directory {sub}")
    for name in ("openflip-shell", "openflip-web-host"):
        target_file(target, "/usr/bin/" + name)
    if target_file(target, audit["LOADER"]) != target_file(target, "/usr/lib/" + LOADER):
        raise ValueError("wrong WPE runtime loader")

    # Resolve the entire dependency closure and every collision before writing.
    # Keep the base libc and loader together. The connectivity build may have
    # different stripping or build flags, so check imports against the final
    # library set for each executable separately.
    pending = {}
    checked = {}

    def inspect(name):
        if name in checked:
            return checked[name]
        program = name in TOOLS
        if not program and name not in NETLINK | SYSTEM:
            raise ValueError(f"unexpected Wi-Fi dependency {name}")
        origin = base if name == "udhcpc" or name in SYSTEM else connectivity
        relative = ("/usr/bin/" if program else "/usr/lib/") + name
        source = target_file(origin, relative)
        data = source.read_bytes()
        if program and not source.stat().st_mode & 0o111:
            raise ValueError(f"{name} is not executable")
        if name == "udhcpc" and (source != target_file(base, "/usr/bin/busybox") or
                                 b"\0udhcpc\0" not in data):
            raise ValueError("expected the base BusyBox udhcpc applet")
        try:
            deps = elf(data, program, None if program else name)
        except ValueError as error:
            if name != "libnl-genl-3.so.200" or "RPATH/RUNPATH" not in str(error):
                raise
            data = clean_genl(data, connectivity, base)
            deps = elf(data, False, name)
        if set(deps) - NETLINK - SYSTEM:
            raise ValueError(f"unexpected Wi-Fi dependency in {name}")
        if program:
            if "libc.so.6" not in deps:
                raise ValueError(f"missing libc dependency for {name}")
            deps.append(LOADER)
        dest = target / relative[1:]
        if not program and os.path.lexists(target / "lib" / name):
            if target_file(target, "/lib/" + name) != target_file(target, relative):
                raise ValueError(f"shadowed library {name}")
        if dest.exists() or dest.is_symlink():
            existing = target_file(target, relative)
            if existing.read_bytes() != data:
                raise ValueError(f"conflicting existing {name}")
            if program and (existing != dest or (existing.stat().st_mode & 0o7777) != 0o700):
                raise ValueError(f"unsafe existing tool {name}")
        else:
            pending[dest] = data
        checked[name] = (deps, *symbols(source))
        return checked[name]

    for tool in TOOLS:
        queue, visited = [tool], set()
        imports, exports = set(), set()
        while queue:
            name = queue.pop()
            if name in visited:
                continue
            visited.add(name)
            deps, required, defined = inspect(name)
            imports.update(required)
            exports.update(defined)
            queue.extend(deps)
        if imports - exports:
            raise ValueError(f"{tool} has unresolved ARM imports: {', '.join(sorted(imports - exports)[:5])}")

    created = []
    try:
        for path, data in pending.items():
            with path.open("xb") as output:
                created.append(path)
                os.fchmod(output.fileno(), 0o700 if path.name in TOOLS else 0o755)
                output.write(data)
    except OSError:
        for path in created:
            path.unlink()
        raise
    return len(created), sum(map(len, pending.values()))


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    for name in ("target", "connectivity", "base"):
        parser.add_argument("--" + name, required=True, type=Path)
    args = parser.parse_args()
    try:
        count, size = stage(args.target, args.connectivity, args.base)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.error(str(error))
    print(f"OPENFLIP_WIFI_USERSPACE_OK tools={len(TOOLS)} added={count} bytes={size}")


if __name__ == "__main__":
    main()
