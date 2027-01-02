# Checking a staged WPE runtime

Run [web-runtime-audit.py](../scripts/web-runtime-audit.py) on a complete, stationary
Linux directory tree before packaging the browser image. It reads the ARM files
directly with Python 3.9+ under Linux or WSL. It never runs target code, calls
`ldd`, searches host libraries, modifies the tree or contacts the phone.

## Examples

From the OpenFlip checkout in WSL, the following checks exercise synthetic ARM
fixtures and the existing browser-free control. The latter should exit 1.

```sh
work="${WORK:-$HOME/.cache/openflip}"
python3 -B tests/test_web_runtime_audit.py
python3 scripts/web-runtime-audit.py "$work/rootfs/target"
```

Prepare the Buildroot prerequisites independently of the browser install. In
PowerShell run `./scripts/dev-volume.ps1 wpe-runtime-base`. In Linux run
`bash scripts/dev.sh wpe-runtime-base`. Use the same work volume and checkout
for all stages. Finish this step before starting WPE compilation. Buildroot
finalises the SDK host tools and staging libraries in place.

The target uses the isolated WPE output and stops after Buildroot's
`target-finalize`. This installs runtime dependencies and generates the system
CA bundle. It leaves the main OS output and phone untouched. The automatic
`--base` audit covers the sandbox helpers, TLS module, their ARM dependencies,
and runtime data. Its success marker is `OPENFLIP_WPE_RUNTIME_BASE_OK`.
Copy that tree to a separate Linux directory for the custom WPE install.

For the browser profile, audit the **final staged root** containing the linked
host, installed WebKit files and finalised Buildroot target packages. For example,
if that tree is staged separately under the work directory, run

```sh
python3 scripts/web-runtime-audit.py "$work/web-runtime/target"
```

The default host is `/usr/bin/openflip-web-host`. For a separately named smoke
binary, add `--host /usr/bin/openflip-web-smoke`. The path is relative to the
target's root and must start with `/usr/bin/` or `/usr/libexec/`.

| Development location | Role |
| --- | --- |
| `$work/wpe-sdk/host` and `$work/wpe-sdk/staging` | ARM compiler, headers and link libraries. [web-host-check.py](../scripts/web-host-check.py) accepts `--sdk "$work/wpe-sdk"` with a matching `WPE_OUT`. |
| `$work/wpe-sdk/target` | Buildroot runtime inputs after `wpe-runtime-base`. The OpenFlip web host and custom WPE install come later. |
| `$work/build/wpe-<full SHA>` | Current Buildroot WPE output for the pinned [shared revision](../webkit/revision). Header checks require its CMake source directory to match the receipt. |
| `$work/wpe-ubuntu-probe/target` and `/mnt/wsl/openflip-build/out/wpe-arm-55a19af` | Historical Ubuntu development sysroot and WPE build tree. These use a different library layout and the probe defaults to `/usr/local`. Configure a fresh Buildroot WPE build with `CMAKE_INSTALL_PREFIX=/usr`, as relocating files alone can leave compiled-in helper paths behind. |

## Acceptance checks

- The host directly needs `libWPEWebKit-2.0.so.1`. The audit checks the ARM
  interpreter, the engine, all three processes in `/usr/libexec/wpe-webkit-2.0`
  and the injected bundle. `openflip-web-host` also needs its ad blocker and the
  table for it in `/usr/lib/openflip-web`. The pinned profile builds the GPU process even when
  the smoke view requests software rendering.
- The sandbox needs `/usr/bin/bwrap` and `/usr/bin/xdg-dbus-proxy`. The audit
  separately checks the GIO GnuTLS module from `glib-networking`, Fontconfig,
  DejaVu Sans, the system CA bundle and the core evdev/US XKB files.
- Every ELF root and its recursive `DT_NEEDED` dependencies must be 32-bit,
  little-endian ARM EABI5 hard-float. Executables need a valid entry point and
  `/lib/ld-linux-armhf.so.3`. The policy searches `/lib` then `/usr/lib` inside
  the candidate. It rejects nonempty RPATH/RUNPATH, path-bearing dependencies,
  unexpected `/usr/local` locations and symlink escapes. Absolute symlinks start
  at the candidate root. Use a stable, unpacked tree with Linux modes and links.

Exit 0 means `OPENFLIP_WPE_RUNTIME_OK`. Exit 1 lists missing or invalid inputs
and prints `OPENFLIP_WPE_RUNTIME_FAIL`. Exit 2 indicates invalid arguments.
The byte count sums successfully checked regular files once per inode. It
excludes unrelated files, filesystem overhead, compression and runtime RAM.

A pass establishes static dependency coverage for this profile. It cannot prove
symbol compatibility, validate certificate trust or every font and keyboard
lookup, discover arbitrary plugins, or establish sandbox operation. Next run the
[offline form](../native/web/host-smoke.c) unprivileged in a disposable ARM Linux
system with the sandbox enabled. Measure the [whole browser service](browser-memory.md)
before enabling browser access on the phone.
