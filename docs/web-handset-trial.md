# Wikipedia first on the Nokia 2720 Flip

**The Nokia rendered the offline Wikipedia portal.** On 1 January 2027
the operator saw the page, reported smooth scrolling and confirmed that
the page resumed from Tools. Live browsing remains a separate test.

| Environment | Verified |
| --- | --- |
| ARM QEMU, two Cortex-A7 cores, 512 MiB, networking disabled | Read-only runtime, sandboxed WPE, a 240 × 320 [Wikipedia snapshot paint](../tests/web/portal.c) and the [offline Wasm form and keypad test](../native/web/tool-probe.c). |
| Nokia TA-1168 | RAM boot, verified read-only runtime, visible WebKit page, physical keypad scrolling and two returns from Tools. |

## Handset results

The earlier shell-only run ended after a [voltage warning](battery-gauge.md).
The new RAM profile explicitly unblanks the inner panel. It opens the
Wikipedia tool after the splash and checks the same RGB565 page signature
as QEMU after a successful framebuffer write. The first transfer of
`41c6c1e4` was interrupted on the host. The operator saw the page, but
only the next two transfers recorded the whole session.

| Boot SHA prefix | First matching page from launch | Wikipedia frames | Key events | Result |
| --- | ---: | ---: | ---: | --- |
| `41c6c1e4` | 16.975 s | 230 | 1 | 60 countdown records |
| `41c6c1e4` | 17.000 s | 812 | 69 | Two returns, after frames 374 and 810 |
| `b800e775` | 16.990 s | 229 | 0 | Revised directions, physical key check pending |

All three runs returned to the diagnostic loader. The frame count includes
repaints. The once-per-second log cannot measure individual key latency.
The first two runs used Left/Right to page. The revised mapping below
keeps the same paging events and puts them on the vertical axis.

## Prepare the offline browser trial

Use the [cover-driver build prerequisites](cover-driver.md#dedicated-image)
and the [lean WPE build](../webkit/README.md) on the prepared WSL volume.
From the OpenFlip checkout run

```sh
python3 -B scripts/cover-driver-build.py --web
```

The [staging script](../scripts/phone-web.sh) audits the ARM runtime and
fetches the [Wikipedia portal](https://www.wikipedia.org/) on the build PC.
The [saved page](../scripts/portal-snapshot.py) runs under `about:blank`
in an ephemeral session. Scripts, external resources and form submission
are blocked. The handset needs no network for this test. The shell starts
one unprivileged WPE host on demand through the [web socket](../board/nokia-beatles/units/openflip-web.socket).

The [builder](../scripts/phone-probe.sh) checks
`OPENFLIP_WIKIPEDIA_SNAPSHOT_OK` and `OPENFLIP_WEB_TOOL_OK` in QEMU before
publishing the pair under `out/nokia-beatles/web/`. Look for
`OPENFLIP_WEB_RAM_OK`. The first two complete runs used a 6,369,280-byte boot image and
a 54,980,608-byte `usr.squashfs`. The initramfs pins the exact byte count
and SHA-256 of its companion file. Keep both checksum files with that build.
The ordinary cover image lacks this receiver.

Run these Windows preflight checks offline. Expect
`OPENFLIP_WEB_PREFLIGHT_OK` and `OPENFLIP_WEB_RUNTIME_CHECKED`.

```powershell
python -B scripts/boot-ram.py --web
python -B scripts/send-web-runtime.py
```

## Run the handset test

Use the existing diagnostic lk2nd Fastboot interface. Keep other USB test gadgets
and serial monitors disconnected. **Never flash this timed image.**
The shell requests power-off after 60 seconds. Its systemd limit is 75 seconds.

```powershell
python -B scripts/boot-ram.py --web --boot
if ($LASTEXITCODE) { throw 'RAM boot failed' }
python -B scripts/send-web-runtime.py --send --watch
if ($LASTEXITCODE) { throw 'Check the transfer and telemetry log' }
```

The [sender](../scripts/send-web-runtime.py) waits for one matching ACM
port and the exact length and digest requested by the phone. Start it
immediately after RAM boot. The [receiver](../native/probe/web-ram.c)
allows 30 seconds for the handshake and 150 seconds for the data. It
checks power, seals and verifies the bytes in memory, then mounts `/usr`
read-only. Only a successful mount produces `OPENFLIP_WEB_RUNTIME_MOUNTED`
on the PC. The transfer uses no microSD card or internal storage writes.
Both VM-BMS and the reference-scaled VADC are checked during transfer
and once per second in the shell. A failed check ends the trial.
`OPENFLIP_WIKI` reports whether a web view is open, whether it has
painted, the cumulative Wikipedia frame count and the first matching
page in milliseconds from automatic launch. The last value starts at −1.

1. Leave the flip open through the splash for automatic launch. If input
   skipped it, press **OK** from Home for Tools. Starting at Stopwatch,
   press **Down five times** to highlight Wikipedia, then **OK**. If a
   previous selection was retained, use the highlighted label.
2. Look for portal content and the **Wikipedia · Offline copy** strip.
   Record time to first paint. In browse mode **Down** and **Up** page
   vertically. **Right** and **Left** select the next and previous links or controls. Check that the
   display responds to the physical keypad.
3. Press the **left softkey** to return to Tools, then **OK** within
   15 seconds to try a warm return. Test **End** to Home and closing and
   reopening the lid. Record blank frames, lost focus and recovery.
   The [keypad](../native/web/keypad.c) uses **Back** for editing or
   browser history, so the left softkey is the direct exit to Tools.

## Later live Wikipedia test

Use the [Wi-Fi first-run trial](wifi-handset-trial.md). The general Browser
requests the live portal after a successful join. The Wikipedia Tool still
uses the saved page. Keep the snapshot and live results separate.

1. On a cleared handset, check power readings, time, network, TLS trust,
   available memory and the physical End key before starting the browser.
   Stop on an unresolved power or thermal warning. Keep a single view.
2. Without `OPENFLIP_WEB_RENDER_NODE`, run the unprivileged site probe
   `openflip-site --wikipedia`. No arguments means offline. The probe uses an
   ephemeral session. It checks the [portal](https://www.wikipedia.org/),
   HTTPS, HTML, a matching word and a non-uniform 240 by 320 paint.
   Only the interactive tool can pass the next step.
3. In Tools open **Wikipedia**. Reach search with Right, type **Moon** by
   keypad, submit with OK, open the English article, page down with Down,
   follow a link, and press Back. Check that the correct article returns.
   Test return to Tools, quick return, End, lid close and reopen. Record any
   point that needs a pointer or loses focus. Keep the same article for
   repeat tests. Use separate results for the portal and the article.
4. Record first visible content, key-to-paint latency, missed frames, CPU,
   whole-service memory peak and pressure events, thermal state and recovery.
   Keep personal URLs, credentials and page contents out of diagnostic logs.

## GPU and fallback

The [Bananarchy Adreno work](https://code.luxferre.top/luxferre/bananarchy/commit/3b9f2ee28d5b027ff0326c371b08dc03afc4e8a4)
separates GPU rendering from the SPI panels. Its [manual](https://code.luxferre.top/luxferre/bananarchy/src/commit/72137a97720d54c9964626e1c4cfac02924d126a/MANUAL.md)
also documents an unreliable WebKit buffer handoff on this specific phone.
Keep LVGL in charge of both panels. WebGL and WebGPU stay disabled.

* Verify the [experimental 6.18 port](../board/nokia-beatles/gpu/README.md),
  GPU firmware, IOMMU mappings, clock limits, thermal protection and reset
  recovery before GPU work on the device. Check the Mesa build recognises
  `0x03000400` as FD304. Test the kernel and userspace together.
* Run [renderer-trial.sh](../native/web/renderer-trial.sh) in a disposable
  environment under the web user, with the [GPU probe](../tests/web/gpu-probe.c)
  installed as `openflip-gpu-probe` and the linked `openflip-web-smoke` on PATH.
  The diagnostic requires FD304 shader readback followed by two different
  correct DMA-BUF paints of the offline form. It retries a failed graphics
  trial once in a fresh CPU process. If both fail, stop. Run
  `bash tests/web/renderer-trial.sh` to test the decision logic with fixtures.
* On success the script emits one environment-file line. Use it only for
  the isolated trial with the matching build and permissions. A comment
  means leave the render node unset. Never source arbitrary log text.
  Buffer import copies the validated pixels to the existing RGB565 frame.
  This is a readback path. Confirm actual GPU work using driver evidence
  and check whether copy costs outweigh the benefit.
* Repeat the Wikipedia sequence. On a live renderer failure return to Tools
  and relaunch with the node unset. Never automatically replay a submission.
  The automatic retry covers only the offline form. No production service
  selects the experimental GPU path yet.

## Video is a separate test

The handset kernel enables V4L2, the media controller, ALSA PCM and
Qualcomm ASoC. The board still needs camera, decoder and audio routing
support. The lean Browser image does not include HTML video playback.
With the playback SDK available, add `--video-test` to the Wi-Fi build
for a separate software VP8 check. It generates 12 silent 240 × 144 frames
and verifies the decoded pixels and timestamps. `OPENFLIP_VIDEO 0 12`
confirms that check only. It gives no playback rate or YouTube result.

[Qualcomm's 205 brief](https://www.qualcomm.com/content/dam/qcomm-martech/dm-assets/documents/qualcomm_product_brief_205_0.pdf#page=2)
lists H.264 and VP8. The handset kernel currently lacks a working video
decoder node and audio path. A GPU success cannot establish video support.
The [playback SDK](../configs/wpe-playback.fragment) includes GStreamer V4L2
discovery, H.264/AAC and WebM decoding. Its [WPE preset](../webkit/playback.cmake)
requests HTML video and Media Source Extensions. It omits the built-in PDF
viewer, Web Audio, WebRTC and capture. Use separate build outputs.

```sh
WPE_PLAYBACK=1 bash scripts/dev.sh wpe-runtime-base
WPE_PLAYBACK=1 bash scripts/dev.sh wpe-configure
WPE_PLAYBACK=1 bash scripts/dev.sh wpe
```

1. Audit the playback runtime and stage its GStreamer plugins, scanner and
   private registry cache. Verify the decoder and audio permissions in the
   sandbox. Allow only the devices actually needed. Retain the web memory cap.
2. Use the [read-only decoder probe](../tests/web/decoder-probe.c) to check
   for Qualcomm decoder queues. A matching queue proves capability only.
   Test a known local 144p then 240p clip with synchronized audio, seeking,
   pause, close, call interruption and return to Tools. Check the selected
   decoder and device activity. Label software results separately.
3. Try the normal [YouTube site](https://m.youtube.com/) in Browser, record
   the actual format offered and verify live playback, audio and keypad
   controls. WebKit compatibility and sustained playback are open questions.
   [WhatsApp](wpe-platform.md#whatsapp-on-the-ta-1168) remains the first
   account and session-recovery trial.
