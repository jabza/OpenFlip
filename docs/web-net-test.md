# Isolated ARM network fixture

Run this Linux test after building the QEMU kernel and read-only base root.
It is independent of the engine build and of the browser smoke guest.

```sh
export WORK=/mnt/wsl/openflip-build/work
python3 -B scripts/web-net-qemu.py
```

The script uses the existing `WORK/kernel`, or the kernel directory specified
in `WEB_KERNEL`. It cross-compiles the small test peer, makes a fresh SquashFS
inside a unique `WORK/web-net.*` directory and boots two ARM guests from it.
Each guest gets two Cortex-A7 cores, 512 MiB RAM and a read-only disk. The
launcher leaves the image, pack log and both serial logs in that directory.

The guests share just an unnamed UNIX stream socket between QEMU processes.
Each emulator inherits one endpoint via `-netdev socket,id=pair,fd=...`.
There is no listener, user-mode NAT, host forwarding, TAP interface, external
resolver or default route. Neither the host's TCP/IP stack nor a LAN service
participates in the fixture. The launcher has no option for live networking.

The server binds DNS on 192.0.2.2 and answers one fixed A question for
`echo.openflip.test.`. It also serves a fixed TCP exchange on port 9080.
Only the fixture receives the capability to bind a low port. The client runs
as UID 988 without capabilities and exercises the system resolver followed by
a real TCP connection to the resolved address. The test passes only when all
guest checks succeed and both guests shut down cleanly.

```text
OPENFLIP_NET_UTC_OK
OPENFLIP_NET_LINK_OK
OPENFLIP_NET_DNS_OK
OPENFLIP_NET_TCP_OK
OPENFLIP_NET_FIXTURE_OK
OPENFLIP_WEB_NET_PAIR_OK 6.18.71-openflip
```

## Optional HTTPS validation

After completing `wpe-runtime-base`, install the host OpenSSL command if it
is missing. Run the opt-in fixture from the same checkout.

```sh
export WORK=/mnt/wsl/openflip-build/work
python3 -B scripts/web-net-qemu.py --tls
```

This adds an ARM libsoup 3 and GIO server and client to the same isolated
network. No browser, phone, real domain or upstream DNS service is involved.
The server binds only 192.0.2.2 on port 9443. Its synthetic DNS name is
`echo.openflip.test`. The launcher generates a one-day local issuer and a leaf
certificate with that single DNS name. The signing key stays outside both
guests. The leaf key is included only in the server image as a root-only
file. systemd provides it to the fixture via a per-service credential.

The client runs three requests, each in a fresh session with no redirects or
proxy. The certificate error handler records the reason and always rejects.

1. The normal system trust store must reject the local issuer as unknown.
2. A session that trusts only the temporary issuer must reject the numeric IP
   because it does not match the certificate's DNS name.
3. With that issuer and the matching host, require a verified TLS peer,
   TLS 1.2 or later, HTTP 200, `text/html` and the exact synthetic page body.

The launcher requires the original DNS, TCP and RTC checks plus these markers.

```text
OPENFLIP_TLS_UNKNOWN_CA_REJECTED
OPENFLIP_TLS_WRONG_NAME_REJECTED
OPENFLIP_TLS_HTML_OK
OPENFLIP_TLS_FIXTURE_OK
OPENFLIP_WEB_TLS_PAIR_OK 6.18.71-openflip
```

The extra trust file is scoped to the two explicit test sessions. The host,
SDK, base system trust bundle and production browser configuration remain
unchanged. In TLS mode temporary keys, guest trees and disks are removed on
exit. Only the test logs are retained.

## Contract for an opt-in web guest

Keep ordinary browser, UI and kernel tests on `-nic none`. In a separate guest
with a dedicated isolated peer, install `tests/web/net-init.sh` and run it via
`/bin/sh` in a privileged setup step before dropping to the application UID.
An independent oneshot unit ordered before the client also works. The client
itself needs no network administration capability.

- Pass `-rtc base=utc,clock=host` and kernel arguments `openflip.webnet=client`
  and `openflip.utc=<host Unix seconds at launch>`.
- Supply one virtio-net device with MAC `52:54:00:4f:46:01` attached to the
  isolated peer. The setup verifies the ARM virt machine, read-only disk and
  root, volatile `/run`, interface driver and address. It ignores the kernel's
  unused, down `sit0` tunnel.
- The script checks that Linux initialised time from the PL031 RTC, compares
  UTC to the host launch epoch and requires at most three seconds of guest
  clock drift from the virtual RTC. This checks consistency with the host,
  whose clock must already be accurate. No network time service is used.
- It assigns `192.0.2.15/24`, disables IPv6 on that link and checks that an
  off-link IPv4 route is unavailable. The existing `/etc/resolv.conf` symlink
  reads the temporary `/run/resolv.conf` pointing only to `192.0.2.2`.

## Boundary for a future site test

The base test covers DNS, TCP and time. The optional test adds HTTPS with a
synthetic certificate chain. Neither runs the WebKit site probe, exercises
live DNS, links an account or establishes WhatsApp Web compatibility. For an
explicitly authorised site test the second endpoint would need a separate
restricted relay. Keep the guest without a default route. The relay would
answer only approved hostnames with isolated virtual addresses, then forward
only their permitted TCP port 443 traffic to verified public destinations.
Keep TLS end-to-end in WebKit using the normal hostname and system trust store.
Block loopback, host-owned, LAN, link-local, reserved and other non-public
destinations on every resolution and connection. Do not expose general host
DNS, host sockets or IP forwarding to the guest. The test fixture contains
no such relay and accepts only the synthetic name.
