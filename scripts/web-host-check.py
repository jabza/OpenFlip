#!/usr/bin/env python3
"""Compile the offline WPE 2.0 host using the ARM probe SDK. Never execute it."""
import argparse
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
WORK = Path(os.environ.get("WORK", Path.home() / ".cache/openflip"))
SDK = WORK / "wpe-ubuntu-probe/target"


def public_headers(temp, build, source):
    # Ninja may still be compiling JSC. Generate only the public WPE headers
    # in scratch space with WebKit's own tools, never in the active build.
    generated = build / "DerivedSources/WebKit/wpe"
    if all((generated / name).exists() for name in ("webkit.h", "WebKitEnumTypes.h")):
        return
    headers = temp / "wpe"
    headers.mkdir()
    api = source / "UIProcess/API"
    unifdef = SDK.parent / "host/usr/bin/unifdef"
    flags = ["-DWTF_PLATFORM_GTK=0", "-DWTF_PLATFORM_WPE=1", "-DUSE_GTK4=0",
             "-DENABLE_2022_GLIB_API=1", "-DENABLE_WPE_PLATFORM=1", "-DUSE_LIBWPE=0",
             "-DUSE_GI_FINISH_FUNC_ANNOTATION=0"]
    # Use the configured public-header list, excluding GTK and legacy APIs.
    with (build / "build.ninja").open() as ninja:
        rule = next(line for line in ninja if line.startswith("build DerivedSources/WebKit/wpe/WebKitEnumTypes.h "))
    names = [Path(path).name for path in rule.split("CUSTOM_COMMAND ")[1].split(" || ")[0].split()
             if path.startswith("DerivedSources/WebKit/wpe/") and path.endswith(".h")]
    inputs = [api / "wpe/WebKitColor.h", api / "wpe/WebKitRectangle.h"]
    for name in names:
        if name == "WebKitVersion.h":
            inputs.append(generated / name)
            continue
        subprocess.run([sys.executable, source / "Scripts/glib/generate-api-header.py", "WPE",
                        api / "glib" / (name + ".in"), headers / name, unifdef, *flags], check=True)
        inputs.append(headers / name)
    subprocess.run(["glib-mkenums", "--template", api / "wpe/WebKitEnumTypes.h.in",
                    *inputs, "--output", headers / "WebKitEnumTypes.h"], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--link", type=Path, metavar="BINARY", help="also link against a completed WPE build")
    args = parser.parse_args()
    source_name = json.loads((WORK / "webkit-src/openflip-source.json").read_text())["source"]
    source = WORK / "webkit-src" / source_name / "Source/WebKit"
    build = Path(os.environ.get("WPE_OUT", ROOT / "out" / ("wpe-arm-" + source_name.split("-")[-1])))
    config = (build / "cmakeconfig.h").read_text().splitlines()
    for feature in ("2022_GLIB_API", "WPE_PLATFORM_HEADLESS", "BUBBLEWRAP_SANDBOX", "WEBASSEMBLY"):
        if f"#define ENABLE_{feature} 1" not in config:
            parser.error(f"WPE needs ENABLE_{feature}")
    if args.link and not (build / "lib/libWPEWebKit-2.0.so").is_file():
        parser.error("libWPEWebKit-2.0.so is not built yet")

    libs = SDK / "usr/lib/arm-linux-gnueabihf"
    env = dict(os.environ, PKG_CONFIG_SYSROOT_DIR=str(SDK), PKG_CONFIG_PATH="",
               PKG_CONFIG_LIBDIR=f"{libs}/pkgconfig:{SDK}/usr/lib/pkgconfig:{SDK}/usr/share/pkgconfig")
    def pkg(option):
        return shlex.split(subprocess.check_output(["pkg-config", option, "gio-2.0", "libsoup-3.0"],
                                                   env=env, text=True))

    with tempfile.TemporaryDirectory() as scratch:
        temp = Path(scratch)
        public_headers(temp, build, source)
        html = (ROOT / "tests/web/host-form.html").read_text(encoding="utf-8")
        (temp / "host-form.h").write_text(json.dumps(html) + "\n")
        includes = [temp, source / "UIProcess/API", source / "WPEPlatform",
                    build / "DerivedSources/WebKit", build / "DerivedSources/WPEPlatform",
                    build / "JavaScriptCoreGLib/Headers", build / "JavaScriptCoreGLib/DerivedSources",
                    SDK / "usr/include/arm-linux-gnueabihf"]
        command = [WORK / "rootfs/host/bin/arm-linux-gcc", f"--sysroot={SDK}",
                   "-mcpu=cortex-a7", "-mfpu=neon-vfpv4", "-mfloat-abi=hard", "-mthumb",
                   "-std=c11", "-Os", "-Wall", "-Wextra", "-Werror", "-D_FILE_OFFSET_BITS=64",
                   *["-I" + str(path) for path in includes], *pkg("--cflags"),
                   ROOT / "native/web/host-smoke.c"]
        if args.link:
            command.extend([f"-L{build}/lib", f"-L{libs}", f"-Wl,-rpath-link,{libs}",
                            "-lWPEWebKit-2.0", *pkg("--libs"), "-o", args.link])
        else:
            command.extend(["-c", "-o", temp / "host-smoke.o"])
        subprocess.run(command, check=True)
        print("OPENFLIP_WPE_HOST_LINK_OK" if args.link else "OPENFLIP_WPE_HOST_COMPILE_OK")


if __name__ == "__main__":
    main()
