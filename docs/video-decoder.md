# Hardware video decoder

The MSM8905 has one Venus core. Linux drives it as a V4L2 memory-to-memory
decoder, which GStreamer finds by itself. The handset kernel contains the
driver, but the decoder is **switched off** in the device tree until the test
below has passed on the phone.

The first run, on 2 January 2027, got as far as the IOMMU. Nokia's firmware was
there, and TrustZone told the size of its page table without an error. Then the
test looked for the device under a wrong name and gave up. In the second run the
IOMMU was ready, and the decoder's driver ended with error -5 and no reason. An
image made with `--trace` says what each of the driver's steps answered. With it
the third run showed that TrustZone accepts Nokia's firmware, and that it starts
and answers. It lists H.264, VP8 and HEVC to decode and H.264 to encode. Then it
refused a session for one of them, and the driver gave up. Patch `0326` leaves a
refused codec out instead.

In the fourth run the decoder appeared, with H.264 and VP8. HEVC was the one that
the firmware refuses (`unsupported codec`). The first clip's size was read
correctly, and then the session ended with an error. The firmware calls itself
`VIDEO.VE.3.0-00056`, and its own messages name this chip `8x09`.

The fifth run decoded VP8: 60 of 60 pictures of 426 × 240 right, at 62 a second
with the trace on. H.264 gave none, whatever the size or the number of buffers.
The driver repeats two settings of the session after it has read a film's size.
The firmware's H.264 half refuses them while the session runs (error 0x1006), and
the driver ends the film, although the firmware was already decoding its third
picture. Patch `0327` sends them only at the start. It hasn't run on the phone yet.

| | |
|---|---|
| Limit | 1080p at 30 frames a second, from Qualcomm's own device tree for this chip |
| Clock | 133 MHz up to 720p30, 267 MHz above |
| First codec to try | H.264. Qualcomm's brief for this chip names H.264 and VP8. |
| Other codecs | The firmware reports its list when the driver starts. The driver can pass on H.264, VP8, MPEG-4, MPEG-2, H.263, HEVC, VC-1 and Xvid, if the firmware has them. |
| Firmware | `venus.mbn`, 658,096 bytes, from the phone itself. KaiOS keeps it in its `system` partition under `/etc/firmware`. It isn't in the modem partition, where the other firmware is. OpenFlip overwrites `system`, so the installation has to save it first. Signed by the maker, so a file from elsewhere won't start. Never commit it. |
| Cost while off | None: no memory, nothing loaded |
| Cost while on | 6 MB of RAM kept for the firmware from boot, then buffers for each video |

## How it is put together

- `handset/patches/0300`-`0304` let 32-bit ARM use the kernel's usual DMA
  code for an IOMMU. Venus needs its buffers between 600 MB and 3.5 GB of its
  own address space, and only that code can promise it.
- `0320`-`0323` are upstream fixes for this generation of Venus.
- `0324` lets the driver turn on the video core's clock before it hands the
  core's power switch to the firmware.
- `0325` adds the chip: clocks, load and memory bandwidth.
- `0326` leaves out a codec that the firmware lists but refuses.
- `0327` doesn't repeat two settings in a running session, which H.264 refuses.
- `handset/dt/30-video.dtso` has three nodes with `status = "disabled"`: the
  decoder, its IOMMU and its memory.

The camera sits behind the same IOMMU. The IOMMU node names only Venus'
context, so the camera's stays as the boot firmware left it.

## Trying it

One RAM test decides whether this works. It is an image of its own: the handset
kernel, one small program ([`native/probe/decoder.c`](../native/probe/decoder.c))
and clips with test patterns. It needs no system, no network and no `userdata`.

```sh
python3 scripts/handset-kernel.py --work $WORK
python3 scripts/decoder-image.py --work $WORK --out out/nokia-beatles/decoder
```

With the phone in the loader, its cable in, its flip open and its battery charged:

```powershell
py -B scripts/decoder-ram.py out\nokia-beatles\decoder          # checks the image
py -B scripts/decoder-ram.py out\nokia-beatles\decoder --boot   # starts it and saves the report
```

It takes about half a minute. Colour bars play on the screen on the way, and the
phone switches itself off. Nothing on the phone is changed: the test mounts
`system` read-only, copies `venus.mbn` into memory and unmounts it.

The decoder and its IOMMU are off when this kernel starts. The test switches
them on one after the other ([`node-on.c`](../native/probe/node-on.c)) once the
computer answers, and it waits until each line has arrived before it goes on.
So the last line names the step that hung. The power chip's watchdog restarts a
hanging phone after 30 seconds.

Then it decodes each clip and compares every picture with the checksum from
ffmpeg's decoder. H.264 has one right result for each picture, so one different
bit counts as wrong.

| Line | What it means |
|---|---|
| `pass` | Firmware, memory, every picture, sleep, a change of size and a jump all work |
| `fail file` | No `venus.mbn`. The phone's `system` isn't that of KaiOS any more |
| `fail iommu` with a reason | Linux, and not TrustZone: the IOMMU's driver didn't take it, or waits for a clock |
| silence after `step iommu`, or `secure init failed` | TrustZone wants something else for this IOMMU. Stop here. |
| `initializing firmware` or `fail decoder its driver gave up`, error -22 | TrustZone refused the firmware |
| `fail decoder its driver gave up`, error -5 | Either TrustZone accepted the description of the firmware but then not the firmware itself, or the firmware started and answered with an error. Use `--trace`. |
| `no decoder for codec` with two numbers | The firmware lists this codec and refuses it with the second number (`HFI_ERR_...` in `hfi_helper.h`). 0x2 is H.264, 0x1000 VP8 and 0x2000 HEVC. |
| `failed to reset venus core`, or a timeout after the firmware has loaded | The core doesn't get a clock or can't reach memory. Add `GCC_VENUS_TBU_CLK` (70) to the IOMMU as a third clock, `tbu`, and try once more. |
| `status stuck at 'off'` | The core's power switch: patch `0324` isn't enough |
| silence after `step decoder` | Something was touched without its clock. Keep the nodes off. |
| `session error: event id:` with a number | The firmware refused something during a film. Its own message beside it names the property. |
| `bad ... wrong=` | It decodes, but not correctly. `first` is the number of the first wrong picture. |
| `other_size` | The pictures are right, but the driver reports a wrong size |
| `bad sleep` | The core stays awake after a film and would empty the battery |

`processor` is the load of both cores together, so 200% is all of it. `fast`
runs without comparing. Its `fps` is the decoder's own speed.

After a pass, set the three nodes to `okay` in the overlay, let `radio.sh` link
the saved file and put `video4linux2` among the browser's plugins. The decoder's
device belongs to the group `video`.

## Tests without a phone

- `tests/handset-video.py OUT` checks the three nodes against the driver.
- `tests/decoder-guest.py OUT` runs the whole test in QEMU. Linux's own test
  decoder, vicodec, stands in for Venus. It shows that the program handles a
  stateful decoder correctly: sizes, cropped edges, a change of size, a jump, the
  end, and that one wrong bit is found. It loads the Venus modules too. It can't
  show Venus itself, its firmware, TrustZone or the IOMMU.
- `tests/test_decoder_ram.py` checks the program on the computer.
