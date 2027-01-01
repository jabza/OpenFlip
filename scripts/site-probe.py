#!/usr/bin/env python3
"""Compile the opt-in site probe without running it or modifying WPE_OUT.

Default: temporary ARM object against the Ubuntu probe SDK. Pass --sdk for a
Buildroot host/output tree. --link BINARY requires the matching finished WPE
build. The executable stays offline unless called with --wikipedia or --whatsapp.
"""
import argparse
import os
from pathlib import Path
import runpy
import shlex
import subprocess
import sys
import tempfile

host = runpy.run_path(str(Path(__file__).with_name("web-host-check.py")))
ROOT, WORK, PROBE = (host[k] for k in ("ROOT", "WORK", "PROBE"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, default=os.getenv("WEB_SDK") or None)
    parser.add_argument("--link", type=Path, metavar="BINARY")
    args = parser.parse_args()
    source, build = host["pinned_build"](parser)
    config = (build / "cmakeconfig.h").read_text().splitlines()
    for feature in ("2022_GLIB_API", "WPE_PLATFORM_HEADLESS", "BUBBLEWRAP_SANDBOX", "WEBASSEMBLY"):
        if f"#define ENABLE_{feature} 1" not in config:
            parser.error(f"requires ENABLE_{feature}")
    extra = []
    if args.sdk:
        tools = args.sdk.resolve() / "bin"
        if not (tools / "arm-linux-gcc").is_file():
            tools = tools.parent / "host/bin"
        cc, pkg = tools / "arm-linux-gcc", tools / "pkg-config"
        unifdef, enums = tools / "unifdef", tools / "glib-mkenums"
        sysroot = Path(subprocess.check_output([cc, "-print-sysroot"], text=True).strip())
        if not sysroot.is_absolute() or not (sysroot / "usr/include").is_dir():
            parser.error("invalid SDK sysroot")
        libs = sysroot / "usr/lib"
    else:
        cc, pkg = WORK / "rootfs/host/bin/arm-linux-gcc", "pkg-config"
        unifdef, enums = PROBE / "host/usr/bin/unifdef", "glib-mkenums"
        sysroot = PROBE / "target"
        libs = sysroot / "usr/lib/arm-linux-gnueabihf"
        extra.append(sysroot / "usr/include/arm-linux-gnueabihf")
    if args.link:
        cache = (build / "CMakeCache.txt").read_text().splitlines()
        soup = next((s.split("=", 1)[1] for s in cache if s.startswith("Soup3_LIBRARY:")), "")
        if not soup or not Path(soup).resolve().is_relative_to(sysroot.resolve()):
            parser.error("WPE_OUT and SDK libsoup differ")
        for key, binary in (("BWRAP", "bwrap"), ("DBUS_PROXY", "xdg-dbus-proxy")):
            if f"{key}_EXECUTABLE:FILEPATH=/usr/bin/{binary}" not in cache:
                parser.error(f"unexpected {key} installation path")
        if not (build / "lib/libWPEWebKit-2.0.so").is_file():
            parser.error("WPE has not finished linking")
        if args.link.exists() or args.link.is_symlink() or args.link.resolve().is_relative_to(build.resolve()):
            parser.error("choose a new output file outside WPE_OUT")

    dirs = [libs / "pkgconfig", sysroot / "usr/lib/pkgconfig", sysroot / "usr/share/pkgconfig"]
    env = dict(os.environ, PKG_CONFIG_SYSROOT_DIR=str(sysroot), PKG_CONFIG_PATH="",
               PKG_CONFIG_LIBDIR=os.pathsep.join(map(str, dirs)))

    def flags(option):
        return shlex.split(subprocess.check_output([pkg, option, "gio-2.0", "libsoup-3.0"],
                                                   env=env, text=True))

    with tempfile.TemporaryDirectory() as scratch:
        temp = Path(scratch)
        host["public_headers"](temp, build, source, unifdef, enums)
        includes = [temp, source / "UIProcess/API", source / "WPEPlatform",
                    build / "DerivedSources/WebKit", build / "DerivedSources/WPEPlatform",
                    build / "JavaScriptCoreGLib/Headers", build / "JavaScriptCoreGLib/DerivedSources",
                    *extra]
        command = [cc, f"--sysroot={sysroot}", "-mcpu=cortex-a7", "-mfpu=neon-vfpv4",
                   "-mfloat-abi=hard", "-mthumb", "-std=c11", "-Os", "-Wall", "-Wextra",
                   "-Werror", "-D_FILE_OFFSET_BITS=64", *[f"-I{i}" for i in includes],
                   *flags("--cflags"), ROOT / "native/web/site-probe.c"]
        if args.link:
            command.extend([f"-L{build}/lib", f"-L{libs}", f"-Wl,-rpath-link,{build}/lib",
                            f"-Wl,-rpath-link,{libs}", f"-Wl,-rpath-link,{sysroot}/lib",
                            "-lWPEWebKit-2.0", *flags("--libs"), "-o", args.link])
        else:
            command.extend(["-c", "-o", temp / "site-probe.o"])
        subprocess.run(command, check=True)
    print("OPENFLIP_SITE_LINK_OK" if args.link else "OPENFLIP_SITE_COMPILE_OK")


if __name__ == "__main__":
    try:
        main()
    except (OSError, subprocess.CalledProcessError) as exc:
        sys.exit(f"site-probe: {exc}")
