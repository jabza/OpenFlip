#!/usr/bin/env python3
"""Audit resolved ARM kernel and optional WPE sandbox configs, entirely offline."""
import argparse
from pathlib import Path
import re


# This is the complete OpenFlip launch path including the optional D-Bus proxy.
# No module loading or new mounts may be assumed during browser startup.
KERNEL = {
    "ARM host": "ARM CPU_V7 ARM_THUMB AEABI VFP NEON MMU BINFMT_ELF MULTIUSER FUTEX",
    "namespaces": "NAMESPACES USER_NS UTS_NS PID_NS NET_NS IPC_NS",
    "seccomp": "HAVE_ARCH_SECCOMP_FILTER SECCOMP SECCOMP_FILTER NET BPF",
    "mounts": "BLOCK SYSFS PROC_FS SHMEM TMPFS DEVTMPFS TTY UNIX98_PTYS",
    "IPC": "MEMFD_CREATE UNIX EVENTFD",
}
SDK = {
    "ARM SDK": "arm cortex_a7 ARM_EABIHF ARM_CPU_HAS_NEON USE_MMU USE_WCHAR TOOLCHAIN_HAS_THREADS",
    "sandbox packages": "PACKAGE_BUBBLEWRAP PACKAGE_LIBCAP PACKAGE_LIBSECCOMP "
                        "PACKAGE_XDG_DBUS_PROXY PACKAGE_LIBGLIB2",
}


def kconfig(path, banner):
    path = path / ".config" if path.is_dir() else path
    lines = path.read_text(encoding="utf-8").splitlines()
    if banner not in lines:
        raise ValueError(f"{path}: expected generated '{banner}'")
    values = {}
    for line in lines:
        match = re.fullmatch(r"# ((?:CONFIG|BR2)_\w+) is not set", line)
        if match:
            key, value = match[1], "n"
        elif re.fullmatch(r"(?:CONFIG|BR2)_\w+=.*", line):
            key, _, value = line.partition("=")
        else:
            continue
        if key in values:
            raise ValueError(f"{path}: duplicate {key}")
        values[key] = value
    return values


def required(values, prefix, groups):
    for group, keys in groups.items():
        for key in keys.split():
            option = prefix + key
            value = values.get(option, "missing")
            if value != "y":
                yield f"{group} requires {option}=y (found {value})"


def kernel_errors(values):
    yield from required(values, "CONFIG_", KERNEL)
    for key in ("CONFIG_OABI_COMPAT", "CONFIG_CPU_BIG_ENDIAN"):
        if values.get(key) != "n":
            yield f"ARM profile requires {key} disabled"
    # Linux 6.18 init/Kconfig allows either IPC implementation.
    if not any(values.get(key) == "y" for key in ("CONFIG_SYSVIPC", "CONFIG_POSIX_MQUEUE")):
        yield "IPC_NS requires CONFIG_SYSVIPC=y or CONFIG_POSIX_MQUEUE=y"


def wpe_errors(build):
    header = (build / "cmakeconfig.h").read_text().splitlines()
    for key, value in (("ENABLE_BUBBLEWRAP_SANDBOX", "1"), ("ENABLE_WPE_PLATFORM", "1"),
                       ("ENABLE_2022_GLIB_API", "1"), ("ENABLE_DEVELOPER_MODE", "0")):
        # WebKit may repeat definitions. Conflicting definitions fail closed.
        found = [line.split()[2:] for line in header if line.split()[:2] == ["#define", key]]
        if not found or any(tokens != [value] for tokens in found):
            yield f"WPE requires {key}={value}"
    version = (build / "DerivedSources/WebKit/wpe/WebKitVersion.h").read_text().splitlines()
    for part, number in (("MAJOR", 2), ("MINOR", 54), ("MICRO", 6)):
        if f"#define WEBKIT_{part}_VERSION ({number})" not in version:
            yield "expected generated WPE 2.54.6 headers"
            break
    cache = (build / "CMakeCache.txt").read_text().splitlines()
    for key, expected in (("PORT", "WPE"), ("BWRAP_EXECUTABLE", "/usr/bin/bwrap"),
                          ("DBUS_PROXY_EXECUTABLE", "/usr/bin/xdg-dbus-proxy"),
                          ("CMAKE_INSTALL_PREFIX", "/usr")):
        actual = [line.partition("=")[2] for line in cache if line.startswith(key + ":")]
        if actual != [expected]:
            yield f"deployment requires {key}={expected} (found {', '.join(actual) or 'missing'})"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernel", type=Path, help="Linux 6.18.71 build directory or generated .config")
    parser.add_argument("--sdk", type=Path, help="also check the Buildroot WPE output or generated .config")
    parser.add_argument("--wpe", type=Path, help="also require a phone-configured WPE build directory")
    args = parser.parse_args()
    try:
        kernel = kconfig(args.kernel, "# Linux/arm 6.18.71 Kernel Configuration")
        reports = {"kernel": list(kernel_errors(kernel))}
        if args.sdk:
            sdk = kconfig(args.sdk, "# Buildroot 2026.11 Configuration")
            reports["sdk"] = list(required(sdk, "BR2_", SDK))
        if args.wpe:
            reports["wpe"] = list(wpe_errors(args.wpe))
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    for name in ("kernel", "sdk", "wpe"):
        if name not in reports:
            print(f"SKIP {name} (not supplied)")
            continue
        for message in reports[name]:
            print(f"ERROR {name} {message}")
        if not reports[name]:
            print(f"OK {name}")
    # These are deployment concerns distinct from launching the sandbox.
    for key, reason in (("CONFIG_INET", "online tools"),
                        ("CONFIG_CGROUPS", "systemd resource control"),
                        ("CONFIG_MEMCG", "whole-service memory accounting")):
        if kernel.get(key) != "y":
            print(f"WARN {key}=y needed for {reason}")
    failed = any(reports.values())
    print("OPENFLIP_WEB_CONFIG_FAIL" if failed else "OPENFLIP_WEB_CONFIG_OK")
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
