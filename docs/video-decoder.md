# Hardware video decoder

The MSM8905 has one Venus core. Linux drives it as a V4L2 memory-to-memory
decoder, which GStreamer finds by itself. It has passed a test of its own on the
phone: every picture right up to 720p in H.264 and VP8, through changes of size and
37 jumps, and asleep between two films. The browser uses it, and [Files](media.md) for videos. The first system with
all of it left out GStreamer's plugin for it, so the processor decoded every film,
with both cores at 94%. Now it's among those that
[go into the browser's folder](../scripts/web-runtime-audit.py). With them the
decoder played a YouTube film on the phone on 2 January 2027: it was at work in all 40 steps
of two seconds, and the browser's share fell to 62 to 130% of 200. Two things
haven't been looked at yet: whether the decoder sleeps again after the film, and a jump.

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
picture.

Without the two the sixth run decoded H.264 at 240p. Every picture was right, twice and
with a sleep in between. Without comparing them the decoder did 326 a second. 180
pictures went to the screen at 30 a second and none was late, with 46% of one
processor for the whole way. Then, as the 360p clip began, the cable's line went
silent, 12 seconds after the start: that image had an older kernel, whose USB port
stopped when the buses slowed down. Patch `0107` is for that.

The seventh run had it, and got through. Every picture was right at 240p, 360p
and 720p and in VP8:

| Size | Pictures a second without comparing | Processor, of 200% |
|---|---|---|
| 426 × 240 | 335 | 57% |
| 640 × 360 | 206 | 58% |
| 1280 × 720 | 123 | 40% |
| 426 × 240 on the screen | 30, none of 180 late | 47% |

The browser's way of making a picture small takes 5.9 ms from the decoder's
memory to 320 × 180. That memory isn't cached. A copy first and then the same from
the copy takes 4.3 ms together.

Then a film that went from 426 × 240 to 256 × 144 while it played crashed the
firmware. The driver asked it to go on by itself at a new size, which it does when
its buffers are large enough, and freed those buffers at the same moment. Patch
`0327` lets the firmware wait instead, as Qualcomm's own driver does.

With it the eighth run got all 90 pictures right through both changes of size. Then
a jump in a film crashed the firmware, one picture after the jump. A picture that
the firmware still needs as a reference waits in the driver. At a jump the driver
gave all pictures back but kept those in its list, so the firmware got them twice.
Patch `0328` empties the list.

The ninth run jumped 37 times in H.264 and VP8, in both orders in which a program can
start again, and every picture was right. At the end the test crashes the firmware on
purpose, to see whether the driver starts it again. It tried, and then read through a
pointer to the encoder, which we don't load. So after such a crash there was no decoder
until the next start, and the processor would have to do its work. Patch `0329` is for
that. With it the tenth run passed: 4.9 seconds after the crash a film played again. The
driver's first try to start the firmware fails, probably because the core still has its
power from before. The second one works.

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
- `0327` lets the firmware wait when a film changes its size, and doesn't repeat a
  setting in a running session, which H.264 refuses.
- `0328` forgets the pictures that waited for the firmware when a film jumps. Without
  it the firmware got them twice and crashed.
- `0329` lets the driver start the firmware again after a crash when the encoder's
  driver isn't loaded.
- `handset/dt/30-video.dtso` has three nodes: the decoder, its IOMMU and its memory.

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

It takes about a minute. With `--on` the decoder is on from the start, as in the
phone's system. If that one stays silent, try it without. Colour bars play on the screen on the way, and the
phone switches itself off. Nothing on the phone is changed: the test mounts
`system` read-only, copies `venus.mbn` into memory and unmounts it.

Without `--on` the decoder and its IOMMU are off when this kernel starts. The test switches
them on one after the other ([`node-on.c`](../native/probe/node-on.c)) once the
computer answers, and it waits until each line has arrived before it goes on.
So the last line names the step that hung. The power chip's watchdog restarts a
hanging phone after 30 seconds.

Then it decodes each clip and compares every picture with the checksum from
ffmpeg's decoder. H.264 has one right result for each picture, so one different
bit counts as wrong.

| Line | What it means |
|---|---|
| `pass` | Firmware, memory, every picture, sleep, a change of size and many jumps all work |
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
| `scale` | How long the browser's way of making a picture small takes, in microseconds: straight from the decoder's memory, the copy alone, and from that copy |
| `crash` | The kernel's last words from the run before, if it crashed. So after a silence, start the same image again. |
| `bad change`, `ok recovery` | The firmware crashed at a new size, and plays again after so many milliseconds. With `--trace` the test makes it crash on purpose if it didn't by itself, as `change crash`. |
| `bad ... jump` | The film didn't go on after a jump. `jumps` jumps twelve times at different pictures. `jumps-gst` does so in GStreamer's order, which starts the queue of the pictures first. |
| `ok ... files` | The same clip through the part that Files uses. `twice` counts pictures that came with a wrong number |
| a warning at `videobuf2-core.h` with VP8 | Harmless. The firmware counts 128 bytes more than the picture has, and the kernel cuts them off. |
| `other_size` | The pictures are right, but the driver reports a wrong size |
| `bad sleep` | The core stays awake after a film and would empty the battery |

`processor` is the load of both cores together, so 200% is all of it. `fast`
runs without comparing. Its `fps` is the decoder's own speed.

## In the phone's system

The three nodes are on. To leave the decoder out, give each `status = "disabled"`.

- Opening the browser, or a video in Files, starts [openflip-web-video.service](../board/nokia-beatles/units/openflip-web-video.service),
  and [web-video.sh](../board/nokia-beatles/handset/rootfs/usr/libexec/openflip/web-video.sh)
  loads the driver. Without the node, the firmware or the driver the processor
  decodes as before. If the phone hung while the driver started, this system
  doesn't try again. `tests/web-video.py` goes through these cases.
- The firmware has to be at `/var/lib/openflip/firmware/venus.mbn`. "Erase
  everything" leaves it there. The installer must save it before OpenFlip goes over
  KaiOS. While KaiOS is still there, as in a RAM test, the script copies it itself.
- The decoder's device belongs to the group `render`, like the GPU. Web pages have
  that one and not `video`, where the cameras are.
- The browser needs GStreamer's plugin `video4linux2`. It prefers such a decoder by itself.
- Files has its own small part for it, [chip.c](../native/media/chip.c), in a program that [may do little else](media.md#why-its-a-program-of-its-own).

## Tests without a phone

- `tests/handset-video.py OUT` checks the three nodes against the driver.
- `tests/decoder-guest.py OUT` runs the whole test in QEMU. Linux's own test
  decoder, vicodec, stands in for Venus. It shows that the program handles a
  stateful decoder correctly: sizes, cropped edges, a change of size, a jump, the
  end, and that one wrong bit is found. The part that Files uses gets the same clips. It loads the Venus modules too. It can't
  show Venus itself, its firmware, TrustZone or the IOMMU.
- `tests/test_decoder_ram.py` checks the program on the computer.
