# Hardware video decoder

The MSM8905 has one Venus core. Linux drives it as a V4L2 memory-to-memory
decoder, which GStreamer finds by itself. The handset kernel contains the
driver, but the decoder is **switched off** in the device tree: nobody has
started it on this phone yet, and it can't be proved without one. Everything
here is untested on the phone.

| | |
|---|---|
| Limit | 1080p at 30 frames a second, from Qualcomm's own device tree for this chip |
| Clock | 133 MHz up to 720p30, 267 MHz above |
| First codec to try | H.264. Qualcomm's brief for this chip names H.264 and VP8. |
| Other codecs | The firmware reports its list when the driver starts. The driver can pass on H.264, VP8, MPEG-4, MPEG-2, H.263, HEVC, VC-1 and Xvid, if the firmware has them. |
| Firmware | `venus.mdt` and its `venus.b00`, `venus.b01` ... from the phone itself. Signed by the maker, so a file from elsewhere won't start. Never commit it. |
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
- `handset/dt/30-video.dtso` has three nodes with `status = "disabled"`: the
  decoder, its IOMMU and its memory.

The camera sits behind the same IOMMU. The IOMMU node names only Venus'
context, so the camera's stays as the boot firmware left it.

## Trying it

One RAM test decides whether this works. Use a phone with a charged battery
and a way to read the kernel log. First copy `venus.*` from the phone's own
firmware partition into `/lib/firmware`. Then switch on the three nodes in the
board description of that one test image:

```sh
dtb=$WORK/handset/openflip-beatles.dtb
for node in /reserved-memory/venus /soc@0/iommu@1e20000 /soc@0/video-codec@1d00000; do
    fdtput -t s "$dtb" "$node" status okay
done
```

Put `blacklist venus_core` in `/etc/modprobe.d` of that image, or the driver
loads by itself and a hang would stop the boot. After the boot run
`modprobe venus-core` and read `dmesg`. The decoder's own module follows by
itself.

| What you see | What it means |
|---|---|
| `/dev/video*` with the name `qcom-venus-decoder`, and no error from `venus` | Pass. The firmware runs. `v4l2-ctl --list-formats-out` shows its codecs. |
| `failed to get iommu secure pgtable size` or `secure init failed` | TrustZone wants something else for this IOMMU. Stop here. |
| `initializing firmware venus.mdt`, or the probe fails with error -22 right after loading | TrustZone refused the firmware. The file isn't this phone's, or is incomplete. |
| `failed to reset venus core` or a timeout after the firmware has loaded | The core doesn't get a clock or can't reach memory. Add `GCC_VENUS_TBU_CLK` (70) to the IOMMU as a third clock, `tbu`, and try once more. |
| `status stuck at 'off'` | The core's power switch: patch `0324` isn't enough. |
| The phone hangs or restarts | Something was touched without its clock. Keep the nodes off and send the last lines of the log. |

After a pass, decode one short local 240p H.264 clip and compare a few frames
with the software decoder's. Then close it and check that
`/sys/devices/platform/soc@0/1d00000.video-codec/power/runtime_status` says
`suspended`. Only then set the three nodes to `okay` in the overlay.

The decoder's node belongs to the group `video`. `tests/handset-video.py OUT`
checks the three nodes against the driver and needs no phone.
