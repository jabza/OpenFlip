#!/usr/bin/env python3
"""Connect two disposable ARM guests only to each other via an inherited socketpair."""
from contextlib import ExitStack
import os
from pathlib import Path
import re
import shlex
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
WORK = Path(os.environ.get("WORK", Path.home() / ".cache/openflip")).resolve()
KERNEL = Path(os.environ.get("WEB_KERNEL", WORK / "kernel")).resolve()
BIN = WORK / "rootfs/host/bin"
TOOLS = WORK / "tools/usr"


def install_tls(root, scratch, log):
    # The SDK is read-only. Assemble all additional files in the guest copy.
    sdk = WORK / "wpe-sdk"
    lib = sdk / "target/usr/lib"
    for source in lib.glob("*.so*"):
        if source.is_file():
            dst = root / "usr/lib" / source.name
            if dst.is_symlink() or dst.is_file():
                dst.unlink()
            shutil.copy2(source, dst, follow_symlinks=False)
    shutil.copytree(lib / "gio", root / "usr/lib/gio", symlinks=True, dirs_exist_ok=True)
    bundle = Path("etc/ssl/certs/ca-certificates.crt")
    (root / bundle).parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(sdk / "target" / bundle, root / bundle)
    flags = shlex.split(subprocess.check_output(
        [sdk / "host/bin/pkg-config", "--cflags", "--libs", "gio-2.0", "libsoup-3.0"], text=True))
    subprocess.run([sdk / "host/bin/arm-linux-gcc", "-std=c11", "-D_FILE_OFFSET_BITS=64",
                    "-Os", "-Wall", "-Wextra", "-Werror", ROOT / "tests/web/net-tls.c",
                    *flags, "-o", root / "usr/bin/openflip-net-tls"], check=True)

    # The issuing key never enters either guest. The leaf key goes only
    # into the second image. Both images and keys are deleted on exit.
    def openssl(*args):
        subprocess.run(["openssl", *args], cwd=scratch, stdin=subprocess.DEVNULL,
                       stdout=log, stderr=log, check=True)

    common = ["-new", "-newkey", "rsa:2048", "-nodes", "-sha256"]
    openssl("req", *common, "-x509", "-days", "1", "-subj", "/CN=OpenFlip test issuer",
            "-addext", "basicConstraints=critical,CA:TRUE,pathlen:0",
            "-addext", "keyUsage=critical,keyCertSign", "-keyout", "ca.key", "-out", "ca.crt")
    openssl("req", *common, "-subj", "/CN=echo.openflip.test",
            "-keyout", "site.key", "-out", "site.csr")
    (scratch / "site.ext").write_text(
        "basicConstraints=critical,CA:FALSE\nsubjectAltName=DNS:echo.openflip.test\n"
        "keyUsage=critical,digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\n")
    openssl("x509", "-req", "-sha256", "-days", "1", "-in", "site.csr", "-CA", "ca.crt",
            "-CAkey", "ca.key", "-set_serial", "2", "-extfile", "site.ext", "-out", "site.crt")
    shutil.copyfile(scratch / "ca.crt", root / "etc/openflip-probe-ca.crt")
    shutil.copyfile(ROOT / "tests/web/net-tls.sh", root / "usr/bin/openflip-net-tls-test")


# Never use the network of the host, SLIRP, host forwarding, TAP, or a LAN bridge.
def build(stage, scratch, tls):
    root = scratch / "root"
    image = scratch / "net.squashfs"
    peer_image = scratch / "fixture.squashfs" if tls else image
    with (stage / "pack.log").open("wb") as log:
        subprocess.run([BIN / "unsquashfs", "-no-xattrs", "-no-progress", "-processors", "2",
                        "-d", root, WORK / "rootfs/images/rootfs.squashfs"], check=True, stdout=log)
        for name, record in [("passwd", "ofnet:x:988:988:Network fixture:/run:/bin/false"),
                             ("group", "ofnet:x:988:")]:
            path = root / "etc" / name
            if re.search(r"^(ofnet:|[^:]*:[^:]*:988:)", path.read_text(), re.M):
                raise RuntimeError("fixture UID or GID in use")
            with path.open("a") as out:
                print(record, file=out)
        subprocess.run([BIN / "arm-linux-gcc", "-std=c11", "-D_FILE_OFFSET_BITS=64", "-Os",
                        "-Wall", "-Wextra", "-Werror", ROOT / "tests/web/net-pair.c",
                        "-o", root / "usr/bin/openflip-net-pair"], check=True)
        shutil.copyfile(ROOT / "tests/web/net-init.sh", root / "usr/bin/openflip-net-init")
        if tls:
            install_tls(root, scratch, log)
        command = '/bin/sh /usr/bin/openflip-net-tls-test' if tls else '/usr/bin/openflip-net-pair'
        units = root / "usr/lib/systemd/system"
        for role in ("client", "fixture"):
            bind = "CAP_NET_BIND_SERVICE" if role == "fixture" else ""
            key = "LoadCredential=tls-key:/etc/openflip-fixture.key" if tls and bind else ""
            (units / f"openflip-net-{role}.service").write_text(f"""[Unit]
Description=Isolated OpenFlip {role}
SuccessAction=poweroff
FailureAction=poweroff

[Service]
Type=oneshot
User=ofnet
Group=ofnet
NoNewPrivileges=yes
CapabilityBoundingSet={bind}
AmbientCapabilities={bind}
{key}
ExecStartPre=+/bin/sh /usr/bin/openflip-net-init
ExecStart={command} {role}
StandardOutput=journal+console
StandardError=journal+console
TimeoutStartSec=115s
""")

        def pack(path):
            subprocess.run([BIN / "mksquashfs", root, path, "-noappend", "-comp", "gzip",
                            "-all-root", "-no-xattrs", "-no-progress", "-processors", "2"],
                           check=True, stdout=log)
        pack(image)
        if tls:
            for suffix in ("key", "crt"):
                dest = root / f"etc/openflip-fixture.{suffix}"
                shutil.copyfile(scratch / f"site.{suffix}", dest)
                dest.chmod(0o600 if suffix == "key" else 0o644)
            pack(peer_image)
    return image, peer_image


def stop_guest(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(3)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


def boot(stack, stage, image, endpoint, role):
    mac = "52:54:00:4f:46:01" if role == "client" else "52:54:00:4f:46:02"
    log = stage / f"{role}.log"
    output = stack.enter_context(log.open("wb"))
    fd = endpoint.fileno()
    epoch = int(time.time())
    args = [
        "qemu-system-arm", "-M", "virt", "-cpu", "cortex-a7", "-smp", "2", "-m", "512M",
        "-nodefaults", "-no-user-config", "-monitor", "none", "-display", "none",
        "-serial", "stdio", "-no-reboot",
        "-netdev", f"socket,id=pair,fd={fd}", "-device", f"virtio-net-device,netdev=pair,mac={mac}",
        "-rtc", "base=utc,clock=host", "-device", "virtio-rng-device",
        "-drive", f"file={image},format=raw,if=none,id=root,readonly=on",
        "-device", "virtio-blk-device,drive=root", "-kernel", KERNEL / "arch/arm/boot/zImage",
        "-append", "console=ttyAMA0,115200 panic=1 root=/dev/vda rootfstype=squashfs ro rootwait "
                   "systemd.getty_auto=no systemd.show_status=false "
                   f"systemd.unit=openflip-net-{role}.service openflip.webnet={role} openflip.utc={epoch}",
    ]
    child = subprocess.Popen(args, stdin=subprocess.DEVNULL, stdout=output,
                             stderr=subprocess.STDOUT, pass_fds=(fd,))
    stack.callback(stop_guest, child)
    endpoint.close()
    return child, log


def await_ready(child, log, tls):
    deadline = time.monotonic() + 60
    while time.monotonic() < deadline and child.poll() is None:
        text = log.read_bytes()
        if b"OPENFLIP_NET_READY" in text and (not tls or b"OPENFLIP_TLS_READY" in text):
            return
        time.sleep(0.1)
    raise RuntimeError(f"fixture did not start, see {log}")


def verify(role, child, log, tls):
    result = child.wait(125)
    text = log.read_text(errors="replace")
    checks = ["OPENFLIP_NET_LINK_OK " + role, "OPENFLIP_NET_UTC_OK", "reboot: Power down"]
    checks += ["OPENFLIP_NET_DNS_OK", "OPENFLIP_NET_TCP_OK"] if role == "client" else ["OPENFLIP_NET_FIXTURE_OK"]
    if tls:
        checks += (["OPENFLIP_TLS_UNKNOWN_CA_REJECTED", "OPENFLIP_TLS_WRONG_NAME_REJECTED",
                    "OPENFLIP_TLS_HTML_OK"] if role == "client" else ["OPENFLIP_TLS_FIXTURE_OK"])
    if result or not all(c in text for c in checks) or re.search(
            r"Kernel panic|Oops:|BUG:|Out of memory:|OPENFLIP_.*_FAIL|Failed to start", text):
        raise RuntimeError(f"{role} verification failed, see {log}")
    print(role, *[tag for tag in checks if tag.startswith('OPENFLIP_')], flush=True)


def main():
    if sys.argv[1:] not in ([], ["--tls"]) or os.getuid() == 0:
        raise SystemExit("Run as an unprivileged user: web-net-qemu.py [--tls]")
    tls = sys.argv[1:] == ["--tls"]
    release = (KERNEL / "include/config/kernel.release").read_text().strip()
    if not re.fullmatch(r"6\.18\.71(?:-openflip)?", release):
        raise SystemExit("Expected the OpenFlip 6.18.71 QEMU kernel")
    if (TOOLS / "bin/qemu-system-arm").is_file():
        os.environ["PATH"] = str(TOOLS / "bin") + os.pathsep + os.environ["PATH"]
        machine = subprocess.check_output(["gcc", "-dumpmachine"], text=True).strip()
        os.environ["LD_LIBRARY_PATH"] = str(TOOLS / "lib" / machine)
    stage = Path(tempfile.mkdtemp(dir=WORK, prefix="web-net."))
    print(f"Guest evidence: {stage}", flush=True)
    with ExitStack() as stack:
        scratch = Path(stack.enter_context(tempfile.TemporaryDirectory(dir=stage))) if tls else stage
        image, peer_image = build(stage, scratch, tls)
        left, right = socket.socketpair(socket.AF_UNIX, socket.SOCK_STREAM)
        stack.enter_context(left)
        stack.enter_context(right)
        fixture = boot(stack, stage, peer_image, left, "fixture")
        await_ready(*fixture, tls)
        client = boot(stack, stage, image, right, "client")
        verify("client", *client, tls)
        verify("fixture", *fixture, tls)
    print("OPENFLIP_WEB_TLS_PAIR_OK" if tls else "OPENFLIP_WEB_NET_PAIR_OK", release)


if __name__ == "__main__":
    main()
