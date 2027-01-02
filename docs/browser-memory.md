# Browser memory on the 512 MB Nokia 2720 Flip

The [shared ARM32 WebKit build](../webkit/README.md) targets the Snapdragon 205. The [earlier stock TA-1168 measurements](handset-tests.md) cover standalone JavaScriptCore only. The shared profile's 8 MiB collection threshold allows the heap to grow. Total WPE memory remains unmeasured.

The [host](../native/web/tool-host.c) handles **one active view** per connection. Each [web tool](web-tool-host.md) has its own sites and storage. Keep the LVGL shell, input handling, telephony and audio outside the browser service. These are the intended behaviours to verify in the full runtime.

## What happens when you switch

| Action | Web trial behaviour |
| --- | --- |
| Boot or use native phone functions | WPE starts only on demand. |
| Open a web tool | Its start screen shows at once. A socket-activated host starts behind it. |
| Go back to the start screen | The page waits, hidden, for as long as the tool is open and memory allows. |
| Leave the tool, or press End | Hide the page for up to 15 seconds if memory allows. |
| Reopen the same tool in time | Show the page if it survived. Its last frame belongs only to that page. |
| Select another web tool | Drop the first connection and open the new profile. No second page is kept. |
| A call, the lock or the closed lid | Hide the page for up to two minutes if memory allows. Keys and both displays stay native. |
| A [ride goes on](web-tool-host.md#while-a-ride-goes-on) | The page stays, hidden, until it is over, as long as 64 MiB are available. If it ends, it opens again after a minute. |
| The page is gone when you return | The tool opens its last address again with its stored data. Unsaved text may be lost. |

A dark screen hides the page too.

The host checks available RAM and its own cgroup charge every three seconds
while hidden. Without compressed memory it wants at least 128 MiB available on
the system and less than 160 MiB charged to the service. With 64 MiB of
compressed memory left the kernel can move the page aside, so its own size
doesn't count and 64 MiB available is enough. A missing reading releases
the page. These are provisional limits for the 512 MiB target. The shell has
deadlines of its own. There is no idle web host at startup, and a page
that isn't open can't notify.

WebKit itself tidies up when a page reaches 140 MiB, and harder at 210 MiB. It
doesn't end a page for its size. The limits of the service do. The host has to say
so with a large number: for 0 WebKit 2.54 takes 90 % of the memory that Linux has,
which is about 360 MiB here, and counts compressed memory too. Our engine takes 0 as
"never" since [that was mended there](https://github.com/jabza/webkit-wpe-arm32/pull/3).

Memory that the engine has freed used to stay with the process until its next
allocation, and mostly that never came. `/etc/openflip-web.env` now has
`MIMALLOC_PURGE_DELAY=0`, which gives it back at once, and `MALLOC_ARENA_MAX=1`. With
a large web app's page in an emulated phone the network process went from 33 to 49 MiB
down to 10 to 13, and the page's process from 114 MiB at most to 98, in the same
processor time.

While a large page loads, hardly any memory is free (3.8 MB in one case on
the phone). The kernel then refuses what has to be in one piece. So the host sends a
picture in parts, tries again 40 ms after a refusal, and never ends for it.

Two features of WebKit are off, because each starts one more web process beside
the page's: service workers and the opener policy (`choose_features` in the host).
A tool has one page, no windows, no offline use and no web notifications. On a PC
one large page went from 391 to 315 MiB with them off, all processes together. What then remains is the page's own script and data.

A site can also ask for pages to be fetched before anybody opens them (speculation rules).
That's off too.

### Uber

Uber draws its map in 3D, two fingers high. On a PC the page with the list of rides
needed 411 MiB with it and 224 without, all processes together, and less than half the
processor time. So tools go without WebGL, and the code for the map, 1.4 MB, [stays away too](../native/web/sites/m.uber.com.js).
That took the processor time from 4.2 to 3.6 seconds. The map now [consists of pictures](web-tool-host.md#ubers-map) instead.
It adds about 9 MiB at the peak of this page (259 to 264 MiB without it, 266 to 274 with it, three runs each)
and 0.3 seconds of processor time. The browser still has WebGL.

Cloudflare's check before Uber's sign-in form is the heaviest page of all. On the phone it kept the page's
main thread busy for 2.5 minutes, with 200 MiB in memory and up to 210 MiB swapped out, on top of the ride
list that was open before. On a PC half of its time goes to JavaScript, a tenth each to collecting garbage and
to asking for every font there is. So the tool [signs in first](web-tool-host.md#signing-in-to-uber), where
Uber lets most people in without it.

The RAM test image has its whole system in memory and may have no compressed
memory. There a page gets 256 MiB and nothing more, so that it ends before the
phone stops.

Hiding uses `wpe_view_set_visible`. This keeps JavaScript and site state in
the same process, and the site may continue doing background work. The
[Linux freezer](https://docs.kernel.org/admin-guide/cgroup-v2.html) is tested
with the helper only. It preserves the memory charge, stalls network processing
and stops the host's watchdog pings. Keep it separate from the web view trial.

## Isolation and saved logins

A fresh view separates navigation history. Only the offline form uses an ephemeral session. Online startup requires private service directories. For a registered Tool with both `STATE_DIRECTORY` and `CACHE_DIRECTORY`, the host creates private per-ID directories for its [network session](https://github.com/WebKit/WebKit/blob/wpewebkit-2.54.6/Source/WebKit/UIProcess/API/glib/WebKitNetworkSession.cpp#L250-L275) and [persistent cookie storage](https://github.com/WebKit/WebKit/blob/wpewebkit-2.54.6/Source/WebKit/UIProcess/API/glib/WebKitCookieManager.cpp#L178-L208). Invalid or incomplete directory settings stop the launch.

Data survives a reboot only if the underlying storage persists. Respect session-only cookies and expiry. Check sign-in, logout and separation across Tools on the actual device. Keep WebKit sandboxing and cross-site process changes enabled. Do not promise web notifications with WPE stopped.

## Memory control

[WebKit can change processes during navigation](https://github.com/WebKit/WebKit/blob/wpewebkit-2.54.6/Source/WebKit/UIProcess/API/glib/WebKitWebContext.cpp#L439-L450). Even a single view can involve a host, networking and multiple web processes. Verify that all browser helpers belong to the same systemd service cgroup. Measure their total charge with [memory.current and memory.peak](https://docs.kernel.org/admin-guide/cgroup-v2.html), alongside system-wide available memory, swap and pressure.

The [web service](../board/nokia-beatles/units/openflip-web@.service) sets
[MemoryMax](https://www.freedesktop.org/software/systemd/man/latest/systemd.resource-control.html)
to 320 MiB across the entire process group, and lets it put 384 MiB more into
compressed memory (zram, see below). That was 256 until Trainline's page filled it on the
phone on 2 January 2027, with only 201 to 222 MiB in use beside it. From there on the kernel
could only take away the browser's program code, and read 150,000 pages of it again within
minutes. The shell and the phone service have `MemorySwapMax=0`,
so they never wait for that. There is no `MemoryHigh`. In a run on the phone with
192 MiB and no swap the kernel passed that line 450 times and the page stood
still, because all it could take away was the browser's own program code.
A group OOM ends the session. A 15-second watchdog checks that the
host's main loop still runs, even if a page is idle. The shell and Phone1
have CPU weight 200 each and the web group 75. Weights divide CPU during
contention and leave idle cores available to WPE.

[Compressed memory](../board/nokia-beatles/handset/rootfs/usr/lib/systemd/system/openflip-swap.service)
is packed with zstd at level 1. On 95 MiB from the process of a large web app's page, 4 KiB at a
time:

| | Packed to | Time to pack | Time to unpack |
| --- | --- | --- | --- |
| lz4 | 36.5 MiB, 1:2.6 | 1 | 1 |
| zstd, level 1 | 24.9 MiB, 1:3.8 | 2.6 | 4.4 |

So a page finds about 12 MiB more for each 95 it has moved there, and a page of
memory still comes back in well under a millisecond. The times were measured on a PC, and the
usual level 3 packs only to 1:3.9.
WebKit itself isn't a candidate for that: its program code is read again from storage,
which takes longer, and `vm.swappiness` of 150 says so to the kernel.

## Offline evidence

- The ARM shell's `OPENFLIP_WEB_WARM_OK` test checks reuse, switching, stale
  frames, cancellation, timeouts and interruption. Its peer is a local fixture.
- `bash scripts/web-qemu.sh helpers` exercises the service under systemd and
  [the SQLite cookie backend](../tests/web/profile-store.c) across separate
  processes. Both tests use synthetic data. The guest is disposable.
- After WPE links, use `OPENFLIP_RESUME_TRIAL=1 bash scripts/web-qemu.sh offline`
  to check visibility transitions and an unsubmitted input in a real WPE
  view. Run the ordinary offline form test separately.
- Never replay a saved form submission to restore navigation. The engine's
  serialized history can contain form state and request bodies. OpenFlip
  leaves credentials, expiry and sign-out to the site and its normal storage.

## Handset tests

1. Measure native Home, the first page, a repeat visit and a browser exit. Confirm no browser processes remain after exit.
2. Alternate between a light page and a heavy site 20 times. Record peak memory during switches, settled memory after each switch and time to usable input. Check for retained views, growing memory, leaked history and lost sign-ins.
3. Compare immediate exit with a 15-second grace period. Check wakeups and battery drain with the lid shut. Keep the grace period only if faster returns justify its cost.
4. Ring the phone at peak page load, during a switch and with a hung browser. Verify answer, two-way audio, end and return to Home. Repeat with a forced browser exit. Reject any policy that loses a call or restarts the shell.
5. Repeat after changing the shared engine pin or profile. Record the Git revision, compiler settings and service limits with each result.
