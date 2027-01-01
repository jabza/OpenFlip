# Phone1 in the RAM image

[openflip-phone.service](../board/nokia-beatles/units/openflip-phone.service)
publishes a small, read-only status snapshot on the system bus. It starts
without a modem. The [image builder](../scripts/phone-system.py) gives it
`openflip-phone` UID and GID 989 in the minimal image, separate from the root
shell and the D-Bus daemon. The account has a locked password. The unit has
an empty capability bounding set and `NoNewPrivileges=yes`.

## Who can do what

The [policy](../native/phone/org.openflip.Phone1.conf) applies to the staged
RAM system. Permissions follow the Unix account attached to a bus connection.

| Caller | Phone1 | ModemManager |
| --- | --- | --- |
| Native shell and boot check, UID 0 | Call `GetStatus` on the exact object and receive `StatusChanged` | No direct method calls or raw signal subscription delivery |
| Dedicated status service | Own `org.openflip.Phone1` and publish its status signal | Introspect the modem subtree, read individual properties, receive property and topology events |
| Other accounts including sandbox clients | No name ownership, method calls or status delivery | No name ownership, method calls or raw signal delivery |

These rules cover ordinary system bus traffic. Root remains trusted for system
administration. A sandbox must run under a separate account and must never
inherit the shell's or service's bus connection. The packaged tree selects the
systemd and Phone1 policies explicitly. It has no ModemManager owner, upstream
policy or D-Bus activation descriptor. Keep the [inactive connectivity
profile](connectivity.md) separate. Before integration, review the combined
policy, account allocation and activation settings. The upstream no-polkit
policy can grant broader access if copied into the same image.

## Status and privacy

Object `/org/openflip/Phone1` implements interface `org.openflip.Phone1`.
`GetStatus()` and `StatusChanged` use signature `biiii` in this order.

1. Whether ModemManager currently owns its bus name.
2. Modem state, from absent (0) through disabled, transitioning, locked,
   enabled and failed (5).
3. SIM state, absent (0), locked (1) or ready (2).
4. Registration code, preserving 3GPP distinctions.
5. Recent signal quality, an integer from 0 through 100.

Unknown integers are `-1`. With no owner the response is
`false, -1, -1, -1, -1`. An owner alone establishes neither registration nor a
working radio.

## Device Info

The systemd shell reads [Phone1](../native/phone/client.c) when running an
interactive session. Open **Tools → Device info**. A known snapshot with no
ModemManager owner shows **Modem service offline**. With a modem present,
the page can show SIM state, network registration and recent signal quality.
Missing readings display as `--`. A genuine 0% is distinct from an unknown
signal. The header and battery rows keep their voltage warnings. No phone
status fields are added to USB reports.

The client watches for name changes and sends one asynchronous `GetStatus`
to the existing unique owner, with activation disabled. Further changes
arrive through `StatusChanged`. A newer signal cancels a pending read.
Loss of ownership or invalid data replaces the readings with
**Phone status unknown**.
If the bus disconnects, the shell retries after five seconds. The keypad
and lid share a poll with the web socket and the bus, including its write
readiness and deadlines. A status change redraws only a visible Device Info
page and cannot wake the cover.

The systemd binary links libsystemd. The static stock kit and UI-only
initramfs use `OPENFLIP_NO_SYSTEM_BUS` and have no D-Bus dependency.

## ModemManager reader

The [reader](../native/phone/status.c) asks the bus for the existing unique
owner, then uses that unique name throughout a sample. It never requests
service activation. It discovers one numeric modem child and requests only
`State`, `Sim`, `UnlockRequired`, `RegistrationState` and `SignalQuality` as
needed. It returns neither the SIM object path nor raw modem properties.
The bus can constrain the method header but cannot whitelist the property
names inside a `Properties.Get` payload. The dedicated account, narrow reader
and exact call-sequence regression test enforce this distinction. Keep all
other programs off this account.

## Offline regression

Run `python3 -B tests/phone-status.py` under Linux or WSL with the OpenFlip
Buildroot cache, QEMU ARM user emulator, D-Bus daemon, Python D-Bus/GLib
bindings and native C compiler available. `WORK` defaults to
`~/.cache/openflip`. Include the project's private tool prefix in `PATH` and
its host libraries in `LD_LIBRARY_PATH` if needed.

The test runs the ARM self-test and stages a temporary image. It imports
only policy elements into fresh private buses on temporary Unix sockets.
Each negative test maps one role at a time to the test runner's UID and
uses synthetic peers. Both well-known and unique destinations must return
`AccessDenied` for forbidden calls. A timeout or unknown method fails the test.
The positive service test combines the two trusted roles on a private bus to
exercise the native reader and its synthetic modem, including owner loss and
stale status. The handset QEMU boot check separately exercises the actual
systemd accounts and expects `OPENFLIP_PHONE_OFFLINE_OK`. Neither test
establishes handset radio functionality.

With the same prerequisites, `python3 -B tests/phone-client.py` checks ARM
linkage, then runs the host client against synthetic services on a private
Unix bus. It covers startup, unavailable and replaced owners, late replies,
invalid data and loss of the bus itself. The same command runs the
[input priority check](../tests/handset-poll.c) using pipes for all three
sources. The ARM shell self-test also checks the Device
Info text and warning layout in all three themes without contacting a bus.

## Isolated ARM system test

Run these from the checkout in WSL with the prebuilt Buildroot toolchain,
target and kernel trees on the development volume. The first command uses
the handset-capable kernel on QEMU's virtual board. The second repeats the
same test with the base QEMU kernel.

```sh
python3 -B scripts/phone-service-test.py
python3 -B scripts/phone-service-test.py --kernel kernel
```

The [runner](../scripts/phone-service-test.py) uses a temporary directory on
`/mnt/wsl/openflip-build`. Use `--volume DIR` for another Linux volume with
the same `work/rootfs`, `work/tools` and `work/kernel-beatles` layout.
`--keep` retains `phone-test.cpio`, the unpacked tree and `console.log` in
the new private directory printed at startup. The archive is an isolated
QEMU test initramfs. It has no phone image header, firmware or radio daemon.

The runner reuses the normal RAM image staging function, compiles the reader
and a [test-only ARM client](../tests/phone-service-guest.c), then boots
systemd directly as PID 1 on one virtual Cortex-A7 with 512 MiB RAM. QEMU
has no attached disk or network interface. The guest starts its own system
bus and the unchanged production Phone1 unit. Two test units replace the UI
for this boot only.

* A dedicated test account, UID 990, must receive the exact D-Bus
  `AccessDenied` error from `GetStatus`. A service failure or timeout fails.
* The root caller checks that ModemManager has no bus owner before and after
  the query. It requires the exact `biiii` signature and the offline tuple.
  The client uses the reply sender's unique bus name to obtain the Unix UID
  and PID from the bus. It reads that PID's Linux status to verify all four
  UID and GID values are 989, all five capability sets are empty and
  `NoNewPrivs` is set.

The host requires the denial, credential and offline markers in order and
a clean guest poweroff. Success prints `OPENFLIP_PHONE_QEMU_OK`. The initial
unknown state is returned by `GetStatus`. `StatusChanged` reports transitions
and is exercised by the private-bus test when its synthetic modem disappears.
