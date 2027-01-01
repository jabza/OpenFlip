# The phone service

[openflip-phone.service](../board/nokia-beatles/units/openflip-phone.service)
stands between the screens and ModemManager. It owns calls, texts, contacts, the
SIM code, mobile data and the phone's records. It's a program of 61 KB for ARM,
needs libsystemd and libsqlite3 and does everything in one thread that never
waits.

**It was tested against a simulated ModemManager only. Nothing here has touched
a real modem, a SIM or a network.**

| File in `native/phone` | What it does |
| --- | --- |
| `phone.h` | What the screens call. `link.c` implements it for the phone. |
| `bus.h` | The names and types that `link.c` and the service share. |
| `status.c` | Main loop, modem state, radio, SIM codes. |
| `calls.c`, `texts.c`, `data.c` | One file for each part of ModemManager. |
| `store.c`, `records.c` | Commands that only save something, and the SQLite file. |
| `device.c` | Requests to the system service. |
| `match.c` | Keypad search and comparing numbers. Needs no Linux. |

## The radio is off until the owner turns it on

That choice is saved, and off on a new phone. With the radio off the service
doesn't enable the modem and refuses to dial or send. If it finds a modem that's
awake, it sets ModemManager's low power state, since disabling alone leaves the
radio on. Then it asks the system service to stop the modem's processor.

Settings has no copy of these choices. It shows what the service says and sends
only what the owner changes: flight mode as `Radio`, mobile data as `Data`, data
abroad with the saved access point as `Apn`.

**Emergency numbers are the one exception.** These are 112, 911 and 999, and
what ModemManager reads from the SIM. Dialling one with the radio off turns the
radio on and leaves it on, so that the emergency service can call back. It works
with a locked SIM and without one:

1. Other calls are ended.
2. The modem is started if it's off. The call waits for it, 15 seconds if
   there's a modem and 60 if its processor has to start first. Then it's tried
   as things are.
3. A locked modem isn't enabled, and no PIN is sent. ModemManager takes the call
   in that state.
4. Without a network ModemManager only lets some numbers through. With a SIM in
   the phone that's 112, 911 and the SIM's own list. If 999 isn't on it, the
   service dials 112, which every GSM network takes as an emergency call. The
   screen and the log show what the owner dialled.

ModemManager only follows a call's state once the modem is enabled. So on a
locked modem an emergency call may show "dialling" even when somebody answered.

## Calls

Two calls at most. A third one is turned away and logged as missed. An answer or
a new call puts the active one on hold first. Every call is in the log, as out,
in, missed or declined, with its length.

A call is saved when it begins. If the service crashes, the call goes on. The
service finds it again at its next start with the time it was answered. If
ModemManager or the modem vanishes, the call ends in the log.

With QMI, ModemManager doesn't say why the other side ended a call. "Busy" and
"refused" are passed on if it ever does. On the Nokia both will look like a
normal end.

## Texts

ModemManager joins the parts of a long text. It keeps each text until it's told
to delete it, and that happens only when the text is on the flash. So texts that
came while the service was down are picked up at its start, and a text that
can't be saved stays on the modem. The same sender, time and words count as the
same text.

Each text is sent once. If that fails the owner gets a notice and can send it
again. If the service stops while one is on its way nobody knows if it left, so
it shows as failed. Every text asks for a delivery report.

Pictures (MMS) aren't supported. Their notice shows up as an empty text.

## SIM codes

Each key press that confirms a PIN or PUK makes one request to the SIM, whatever
the answer is. While it's open a second one is refused. The test counts the
requests, also across a restart.

## Mobile data

The access point, user name, password and roaming are settings. Roaming is off
until the owner allows it. The service connects once it has a network. Without a
name from the owner it takes the internet access points that the
[provider list](https://gitlab.gnome.org/GNOME/mobile-broadband-provider-info)
has for the SIM's operator, four at most, and then an empty name, which leaves
the choice to the network. It stays with the one that works.

If none does, it starts over after a minute, then after two, up to every half
hour. It tries at once if the network or a setting changed, or if the link had
held for a minute.

The [system service](connectivity.md#mobile-data) gives the interface its address.
`GetLink` and `LinkChanged` tell its name, IPv4 address, prefix, gateway, DNS
servers and MTU.

`GetTime` and `TimeChanged` give the network's clock and its offset from UTC. An
answer older than 12 hours is no answer. The shell [sets the phone's
clock](phone-platform.md#the-clock) from it if the owner wants that.

## Records

One SQLite file, `/var/lib/openflip-phone/records.db`. The service is its only
writer. In the RAM images it's gone at power-off.

* **The battery can be pulled at any time.** SQLite's rollback journal with full
  syncing means a change is either complete or never happened. One that was
  confirmed is on the flash.
* **A damaged file** is renamed to `records.db.damaged1` and replaced by an
  empty one. The settings are in it too. If that happens at the start, the radio
  is off.
* **The shell only reads it.** The file has mode 0640 and its directory 0750.
  The shell runs as root with the right to set the clock and no other, so it
  has to obey file permissions like everyone else. Its unit puts it in the group
  `openflip-phone`. A write-ahead log would need a shared file that readers can
  write to. This is another reason for the rollback journal.
* **The call log** keeps the last 500. Texts are never dropped by themselves.
  Deleted ones are overwritten.
* `user_version` holds the number of the layout. New versions add steps in
  `records.c` and only ever add to the tables, so older software can read the
  file after an update is rolled back.

libsqlite3 takes 1.1 MB in the image before compression.

## Who can do what

The account `openflip-phone` has UID and GID 989 in the minimal image and a
locked password. It's a member of the group `openflip`, to which Device1 answers. The unit has an empty capability bounding set and
`NoNewPrivileges=yes`. The [policy](../native/phone/org.openflip.Phone1.conf)
follows the Unix account attached to a bus connection.

| Caller | Phone1 | ModemManager |
| --- | --- | --- |
| Native shell and boot check, UID 0 | Every command and signal | Nothing |
| The phone service | Owns the name and sends the signals | Only the methods it uses, by name, and the signals it needs |
| Other accounts including sandbox clients | Nothing. They don't get the signals either | Nothing |

The service checks once more that a command comes from root, so a mistake in the
policy doesn't let others dial. `GetStatus` is the one method without that
check.

Root remains trusted. A sandbox must run under a separate account and must never
inherit the shell's or the service's bus connection. The image has no
ModemManager, no upstream policy for it and no D-Bus activation. Keep the
[inactive connectivity profile](connectivity.md) separate. ModemManager's own
policy lets every account send commands, so it must not be copied into the
image.

Numbers and texts travel over the bus to the shell alone. The service writes no
log, and nothing of this is in the USB reports.

## On the bus

Object `/org/openflip/Phone1`, interface `org.openflip.Phone1`. `bus.h`
describes each type.

| Reading | Signal | |
| --- | --- | --- |
| `GetStatus` `biiii` | `StatusChanged` | Is there a ModemManager, modem, SIM, registration, signal |
| `GetDetail` `bbiissi` | `DetailChanged` | Radio, PUK needed, attempts left, data, operator, emergency numbers, country |
| `GetCalls` `a(uiixs)ib` | `CallsChanged` | Calls, audio route, microphone off |
| `GetLink` `ssusasu` | `LinkChanged` | The mobile data interface |
| `GetTime` `xi` | `TimeChanged` | The network's clock in ms since 1970, 0 if unknown, and its offset in minutes |
| | `RecordsChanged` `u` | Which tables to read again |
| | `Event` `iss` | A text came, a call was missed, a text wasn't sent |

Commands return once the request is accepted, not when it's done. They give
`RadioOff`, `Busy`, `NotSaved` or `InvalidArgs` if it isn't.

Unknown numbers in the status are `-1`. With no ModemManager it's `false, -1,
-1, -1, -1`. Modem states go from absent (0) through disabled, changing, locked
and enabled to failed (5). The SIM is absent (0), locked (1) or ready (2).
Registration keeps the 3GPP codes. Signal is 0 to 100. The country is the first
three digits of the network's number, such as 234 for the United Kingdom.

The service asks the bus who owns ModemManager's name, and talks to that owner
only. It never starts it that way. It reads named properties one after another
and uses exactly one modem. With two it says "unknown".

## The system service

`org.openflip.Device1` at `/org/openflip/Device1` does what needs more rights.
It's written separately. Calls and texts work without it, but without sound on
the real phone. The shell [asks it for other things](phone-platform.md#sounds-vibration-and-the-torch).

| Method | When |
| --- | --- |
| `Radio(s "cellular", b)` | Starts or stops ModemManager, and the modem's transmitter with it |
| `Radio(s "flight", false)` | Before an emergency call, since in flight mode the device only remembers the request above |
| `CallAudio(s)` | `earpiece`, `speaker`, `headset`, `bluetooth` when a call starts or the route changes, `off` when the last one ends |
| `MicMute(b)` | The owner mutes a call, and when it ends |
| `Inhibit(s "phone") → h` | As soon as a call or text is seen. The phone may sleep when the descriptor is closed |

Each request is made once. If Device1 starts later it's told the present state.
If it says during a call that `call_audio` has stopped, for example because the
modem's processor started again, it gets `CallAudio` once more, 8 times at most.
Between the moment the modem wakes the phone and the `Inhibit` request nothing
here keeps it awake.

## Device Info

The shell reads everything through [link.c](../native/phone/link.c). **Settings >
About** shows the SIM, the network and its signal. Missing readings show as `--`.
No phone status is added to USB reports.

If the bus disconnects, the shell asks again after five seconds. The keypad and
lid share a poll with the web socket and the bus, and keys always go first. The
[input priority check](../tests/handset-poll.c) covers that.

The systemd binary links libsystemd. The static stock kit and UI-only initramfs
use `OPENFLIP_NO_SYSTEM_BUS` and have no D-Bus dependency.

## Tests on a PC

```sh
cc -std=c11 -fsanitize=address,undefined tests/phone-match.c native/phone/match.c -o /tmp/match && /tmp/match
cc -std=c11 -fsanitize=address,undefined tests/phone-records.c native/phone/match.c -lsqlite3 -o /tmp/records
mkdir /tmp/records.d && /tmp/records /tmp/records.d
/usr/bin/python3.12 -B tests/phone-modem.py
/usr/bin/python3.12 -B tests/phone-status.py
```

[phone-modem.py](../tests/phone-modem.py) runs the service and `link.c` with
sanitizers on a private bus with a simulated ModemManager and Device1. It covers
the calls, texts, codes, data and failures described above, kills the service at
any moment, damages its file and lets another account try its luck. It needs no
ARM toolchain. Names of tests can follow the command. As root the service gets
an account of its own and the last part runs too. The simulation follows the
source of ModemManager 1.24.2, but it's our reading of it.

[phone-records.c](../tests/phone-records.c) kills a writer 60 times and checks
that every confirmed text is there. That shows a crash is safe. A real power cut
also depends on the flash and wasn't tested.

[phone-status.py](../tests/phone-status.py) checks the exact questions to
ModemManager and the policy for each role, against both the well-known and the
unique name. A timeout doesn't count as a refusal. With the Buildroot tree in
`WORK` it also runs the ARM self-test and uses the staged image.

## Isolated ARM system test

Run these from the checkout in WSL with the prebuilt Buildroot toolchain, target
and kernel trees on the development volume. The first command uses the
handset-capable kernel on QEMU's virtual board. The second repeats the same test
with the base QEMU kernel.

```sh
python3 -B scripts/phone-service-test.py
python3 -B scripts/phone-service-test.py --kernel kernel
```

The [runner](../scripts/phone-service-test.py) uses a temporary directory on
`/mnt/wsl/openflip-build`. Use `--volume DIR` for another Linux volume with the
same `work/rootfs`, `work/tools` and `work/kernel-beatles` layout. `--keep`
retains `phone-test.cpio`, the unpacked tree and `console.log` in the new
private directory printed at startup. The archive is an isolated QEMU test
initramfs. It has no phone image header, firmware or radio daemon.

The runner reuses the normal RAM image staging function, builds the service and
a [test-only ARM client](../tests/phone-service-guest.c), then boots systemd
directly as PID 1 on one virtual Cortex-A7 with 512 MiB RAM. QEMU has no
attached disk or network interface. The guest starts its own system bus and the
unchanged production Phone1 unit. Two test units replace the UI for this boot
only.

* A dedicated test account, UID 990, must receive the exact D-Bus `AccessDenied`
  error from `GetStatus`. A service failure or timeout fails.
* The root caller checks that ModemManager has no bus owner before and after the
  query. It requires the exact `biiii` signature and the offline tuple. The
  client uses the reply sender's unique bus name to obtain the Unix UID and PID
  from the bus. It reads that PID's Linux status to verify all four UID and GID
  values are 989, all five capability sets are empty and `NoNewPrivs` is set.
* It then saves a contact and is refused a call. As root without capabilities
  but with the service's group, like the shell, it can open the records for
  reading and not for writing. The other account can't open them at all.

The host requires the denial, credential, offline and records markers in order
and a clean guest poweroff. Success prints `OPENFLIP_PHONE_QEMU_OK`. The initial
unknown state is returned by `GetStatus`. `StatusChanged` reports transitions
and is exercised by the private-bus test when its synthetic modem disappears.
