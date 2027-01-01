# WPE sandbox prerequisites on the TA-1168

The generated 6.18.71 ARM configurations for the handset and QEMU have the
kernel facilities checked here. The Buildroot 2026.11 WPE SDK configuration
selects the sandbox packages. The earlier Ubuntu probe used `/usr/local` and failed
the deployment prefix check. The [current ARM32 build](../webkit/README.md)
uses the Buildroot SDK and installs under `/usr`. These checks read configuration
only.

## Offline check

Run from the OpenFlip checkout. All inputs are read as text. The script does
not query the running kernel, start processes from the target or change settings.

```sh
work="${WORK:-$HOME/.cache/openflip}"
python3 -B tests/test_web_kernel_check.py
python3 scripts/web-kernel-check.py "$work/kernel-beatles" --sdk "$work/wpe-sdk"
python3 scripts/web-kernel-check.py "$work/kernel/.config"
```

Use the generated `.config` or its containing directory for the exact kernel
intended for the image. Requested fragments omit derived options and cannot
establish the resolved configuration. For the full configuration check, add
the **matching** WPE CMake build directory. The default comes from
[the pinned revision](../webkit/revision). If you set `WPE_OUT` during the
build, use the same value here.

```sh
python3 scripts/web-kernel-check.py "$work/kernel-beatles" --sdk "$work/wpe-sdk" \
  --wpe "${WPE_OUT:-$work/build/wpe-$(cat webkit/revision)}"
```

Exit 0 means supplied configurations passed. Exit 1 reports unmet requirements.
Exit 2 indicates unreadable inputs, ambiguous Kconfig assignments or a different
kernel/Buildroot profile. `SKIP` identifies omitted optional checks. The audit
does not establish that WPE was compiled with the supplied SDK or that the
files have reached the image. Run the [runtime audit](web-runtime.md) on the
assembled root separately.

## What the profile checks

The [checker](../scripts/web-kernel-check.py) expects built-ins. The RAM image
cannot assume that additional kernel modules can be loaded when a Tool opens.

| Area | Evidence in the pinned source |
| --- | --- |
| ARM executable and thread support | The Cortex-A7 host uses Thumb, hard-float EABI, VFP and NEON. ARM `arch/arm/Kconfig` selects seccomp filter support for AEABI without OABI compatibility. |
| Namespaces | Linux `init/Kconfig` defines user, UTS, PID, network and IPC namespace support. IPC namespaces require either SysV IPC or POSIX message queues. Buildroot's `package/bubblewrap/bubblewrap.mk` requests user namespaces. The phone kernel is built separately. |
| Mounts and device view | WPE requests a fresh device view, procfs, tmpfs, read-only `/etc` and selected sysfs paths. Linux `block/genhd.c` creates `/sys/block`. OpenFlip mounts devtmpfs. `fs/devpts/Makefile` builds devpts under `UNIX98_PTYS`. The mount namespace implementation is in `fs/namespace.c`, included by `fs/Makefile`. There is no separate mount namespace switch to enable here. |
| IPC and filtering | WPE passes arguments in sealed memfds and a seccomp BPF filter via a file descriptor. Linux `fs/Kconfig` selects `MEMFD_CREATE` for tmpfs. `arch/Kconfig` and `net/Kconfig` supply the filter dependencies. The classic seccomp filter path does not require the general eBPF syscall. WebKit uses Unix sockets, descriptor passing and eventfd semaphores. |
| Userspace | The SDK profile checks the ARM ABI, threads, wide characters, GLib, libcap, bubblewrap, libseccomp and xdg-dbus-proxy. The optional WPE check reads generated 2.54.6 headers and CMake paths for the WPE 2.0 GLib API, sandbox and helpers. |

The checks for IPv4 and cgroup memory accounting are advisory. The offline
form needs no Internet access. A 512 MiB phone still needs whole-service
[memory measurements](browser-memory.md). The current handset configuration
has `MEMCG=y` and `PSI` disabled. Use actual cgroup counters and available
memory for this build. Pressure-stall metrics cannot be assumed.

## Runtime boundaries requiring an ARM test

The shared [ARM32 source](../webkit/README.md#exact-source) at `44d8f92d`
contains the following launch paths under
`Source/WebKit/UIProcess/Launcher/glib/`.

- `BubblewrapLauncher.cpp` requests UTS and PID isolation in the normal
  launch path and network isolation for web content. The web process's
  explicit IPC unshare is inside the GTK Wayland branch. Do not claim a
  separate IPC namespace for WPE web content from the kernel option alone.
- The same launcher starts the network process directly as a trusted process.
  Keep its unprivileged service identity, filesystem permissions and cgroup
  under review. A sandboxed web process alone cannot establish isolation of
  all browser helpers.
- `XDGDBusProxy.cpp` launches a filtered proxy under bubblewrap only when it
  has arguments for a session or accessibility bus. The proxy requests IPC
  isolation and retains host network access for Unix sockets. It needs a
  writable private runtime directory. This is separate from the handset
  [Phone1 system bus policy](phone-service.md).

After staging, use a disposable ARM system with the intended unprivileged
service, a private runtime directory and the normal protections enabled.
Verify actual mount visibility, namespace creation and limits, descriptor
passing, seccomp filter installation and the offline form. Exercise the proxy
separately with an isolated test session bus and confirm filtering. An offline
page can succeed without launching a proxy. Treat any missing expected
isolation as a failed test.

This review used the cached WPE and kernel sources, Buildroot package recipes
for bubblewrap 0.13.1 and xdg-dbus-proxy 0.1.9, and generated configurations.
The [helper test](../webkit/README.md#test-the-foreground-process) exercises the
service separately from the full WebKit runtime.
The device-view requirements are conservative for this image. Kernel symbols
alone cannot establish that helper-specific mount operations, service policy,
runtime directories or resource limits permit a successful launch.
