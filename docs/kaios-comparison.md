# OpenFlip and KaiOS on the Nokia 2720 Flip

The comparison is for the international 2019 TA-1168, stock firmware
22.01.17.02, and the current OpenFlip 1.0.0 development work. The strongest
reason to choose OpenFlip is control over which work needs a web engine.
KaiOS is still the working reference for everyday phone use.

## What changes for the owner

| Area | Stock KaiOS | OpenFlip | What still needs proof |
| --- | --- | --- | --- |
| Keys and screens | Built-in web apps provide the interface on Gecko. | Native LVGL 9.4.0 owns the keypad, Home, Tools and both displays. The phone can render these without starting WPE. | Check input under web and radio load on the same build. |
| Calls and texts | The shipped software handles calling, SIM selection, contacts and messages. | A [native phone service](phone-service.md) outside the UI owns calls, texts and contacts. It has only met a simulated modem. | Register a SIM on the intended network, test incoming and outgoing calls, two-way audio, SMS, wake and interruption. |
| Browsing | [Nokia's guide](https://www.hmd.com/en_gb/support/nokia-2720-user-guide/browse-the-web) uses the scroll key to move a mouse cursor. | A [highlight](web-tool-host.md#moving-around-a-page) moves between the links, buttons and fields of a page with the arrow keys. OK taps it. [A pointer](web-tool-host.md#the-pointer) is in the page's menu for what has to be dragged. | Use the sites on the phone with its keypad. 2, 4, 6 and 8 drag a map, and * and # zoom it. The pointer has answered a check with a slider on the phone, in an earlier build. |
| Web apps | KaiStore distributes apps written for the platform. The old WhatsApp client has been retired. | Uber, Maps, Trains, YouTube, Claude and Wikipedia each have a native start screen and their own sign-in. Browser opens any HTTPS site. | Test the actual sites at 240 by 320 with keys. |
| Switching | Behaviour depends on the built-in or installed app. | Keep one page for up to 15 seconds after leaving its tool, and up to two minutes behind a call or the closed lid, when memory permits. Switching web tools releases it. A later launch uses site storage. | Test what each site persists after a cold launch, reboot and logout. A draft can disappear. |
| Battery | The stock software integrates the modem, charger and standby functions. | Event-driven native screens and six-second cover wake limit display work. The browser can exit completely. | Verify battery readings, suspend, incoming-call wake and standby. Animated rain and a busy web page both cost energy. |
| Hardware coverage | Camera, Wi-Fi, Bluetooth, recorder, radio and accessibility features are available in the original interface. | Native owners can start hardware only when needed. Only a subset of hardware is working. | Qualify the individual drivers and workflows. A launcher entry does not demonstrate a working camera or network. |
| Maintenance | The manufacturer distributes OS updates. | The project can build the kernel, native services and shared web engine on its own schedule. Signed A/B updates are designed to recover a previous bootable system. | Fit the complete images, verify signatures, interrupt writes and prove rollback on the handset. |
| Privacy and security | KaiOS documents secure boot support, SELinux and process isolation. | Private tool profiles, an unprivileged web service and a read-only OS reduce what web code can reach. | Qualify the actual WPE sandbox, storage protection and boot trust. The present diagnostic loader is unlocked. |

Stock references include the [Nokia 2720 user guide](https://www.hmd.com/en_gb/support/nokia-2720-user-guide/calls),
[KaiOS 2.5 architecture](https://developer.kaiostech.com/docs/),
[KaiStore overview](https://developer.kaiostech.com/),
[platform security baseline](https://developer.kaiostech.com/docs/introduction/baseline/),
[manufacturer updates](https://kaiostech.com/knowledge-base/check-update-software-version/)
and the [WhatsApp retirement notice](https://announce.data.kaiostech.com/).

## What the same hardware can tell us

The [stock handset inventory](handset-tests.md) reported Linux 3.10.49,
two Cortex-A7 cores and 409,248 KiB of visible RAM, about 400 MiB.
The nominal 512 MB cannot all be budgeted for applications. The usable
amount under the OpenFlip kernel with the modem online still needs checking.

OpenFlip uses Buildroot, Linux 6.18.71 and systemd. During a [physical RAM
boot](handset-boot.md), the shell reported 4,362 main-panel draws across
290 seconds. This is about 15 draws per second, consistent with the 66 ms
rain timer. That run had no key presses. It cannot establish end-to-end input
latency or a speed advantage over KaiOS. Another lab build verified lid
events, the cover screen, volume wake and returning to Tools.

A 240 by 320 frame in RGB565 takes 150 KiB. The packed display path now
reuses its previous-frame buffer and writes damaged rows. For a menu change
the shell can send the changed band rather than repainting the whole panel.
This [display path](../native/handset.c) and the [ARM draw test](../tests/handset-draw.c)
explain the engineering change. Actual power and responsiveness remain
handset questions.

## A slow website during a call

The [architecture](architecture.md) keeps key handling in the native shell.
The phone service owns call state outside the web service. The web group has a 192 MiB reclaim threshold,
a 256 MiB maximum and no swap. These limits cover the host and its helpers
together. They reserve no RAM in advance. A 512 MiB ARM guest verified
the limits, refusal of a second host, watchdog cleanup and a new connection
using a test host. The [profile test](../tests/web/profile-store.c) verifies
synthetic cookies across processes. Neither observation establishes a live
site login or a working call.

The decisive test is to receive and answer a real call while a heavy page
is loading, verify audio in both directions, then reopen the tool and check
whether the account remains linked. First test rendering on [Wikipedia](web-handset-trial.md).
Then sign in to a site and use it by keypad. WebGL and
media features are deliberately limited in the [initial profile](../webkit/README.md).
Live maps, media and background notifications are open questions.

## Release decision

KaiOS can run independently of a development PC. OpenFlip still uses RAM
boots through a diagnostic loader. Factory radio firmware and per-device
calibration remain necessary. The source of OpenFlip and its browser engine
is public.

Keep the existing partitions and recovery material intact until the
[release checks](roadmap.md) pass. The [battery discrepancy](battery-gauge.md)
must be resolved before more powered handset trials. The [A/B storage
simulation](slot-store.md) gives us a way to test update failures offline
while the full browser, radio and boot path are brought up.
