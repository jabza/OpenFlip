# Rear camera

The camera is a V4L2 device with 800 × 600 RGB24 pictures. There are two
builds of the same driver, both from the
[Bananarchy project](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/src/msm8905-cam/msm8905-cam.c)
(GPL-2.0-only):

| Kernel | Driver |
|---|---|
| Handset | `msm8905-cam`, built with the kernel by [patch 0330](../handset/patches/0330-nokia-2720-rear-camera.patch). It loads by itself. |
| RAM tests | The module that `scripts/camera-module.sh` makes with [beatles.patch](beatles.patch) |

The handset one is untested on the phone. So is the brightness below, in both.

## Without stops

[Patch 0501](../handset/patches/0501-nokia-2720-camera-without-stops.patch) is
for the handset only. The first driver stopped the sensor for every picture, as
there was one buffer and a running sensor would have written over it. Now there
are three. At the end of a picture a thread closes the ISPIF, waits a moment for
the last writes, and points the VFE to another buffer. The registers and their
order are those of a single picture. That takes 5 ms of the 14 ms before the
sensor sends the next one.

| Program asks for | Gets |
|---|---|
| RGB24, or nothing | 800 × 600, as before |
| RGB565 | 240 × 320, upright. In less light the gain goes up to 14.7 times before a picture takes longer than 1/15 s |
| RGB565 and `V4L2_MODE_HIGHQUALITY` in `VIDIOC_S_PARM` | The same, and after it 800 × 600 bytes of grey for a QR reader, as the sensor has them: upside down. `bytesused` counts both |

An exposure is written between two pictures and may count two pictures later. The
brightness of those in between is not used.

If no picture arrives within a second, the kernel's log says `no picture from a
running sensor`, and the driver goes back to stopping for each one. So does
`echo 1 > /sys/module/msm8905_cam/parameters/single` for whoever opens the
camera next. If the picture looks wrong, try that first: it tells a wrong
register from a wrong idea.

`python3 tests/camera-driver.py` runs the driver from the patches on a simulated
phone, with the sensor, the two blocks behind it and time made up. No picture
that it hands out was written by two, also when the phone is busy.

## Brightness

On the phone the picture was too dark. The original driver showed the sensor's
values as they came: linear light, which needs a curve before it looks right
on a screen, and always the same exposure (1152 lines, 31 ms) and gain. An 18
percent grey card, meant to come out at 46 percent, came out at 18 or less.

Both patches now add the same file, `msm8905-cam-tone.h`. For each picture it

- takes off the black level: the darkest hundredth, at most 64 of 1023. The
  sensor's true one isn't known, so this follows the picture.
- balances red and blue against green so that the average is grey, up to 2.5
  times.
- applies the sRGB curve, from all ten bits of the sensor.
- measures every 64th pixel, the middle fourfold, and sets the exposure for an
  average of 45 percent. It waits two pictures after each change.

| Limit | Value | From |
|---|---|---|
| Exposure, registers 0x03 and 0x04 | 4 lines up to 16 less than the frame | `EXP_MIN` and `EXP_MARGIN` in Linux's `gc08a3.c` and `gc05a2.c`. The registers are in `gc2145.c`. |
| Blanking, registers 0x07 and 0x08 | 512 to 3328 lines | At least what the sensor's table has. `gc2145.c` allows 8191. 3328 is where a picture takes 1/8 s. |
| Sensor gain | as in its table | The registers for more (0x20, 0x22, 0xb6) aren't in any driver in Linux, so they are left alone. |
| Gain in the driver's own table | 1 to 4 times | Our choice. More shows mostly noise. |

Exposure comes first and the gain after it. In the dark that means 8 pictures
per second, and a moving hand blurs.

On the phone this was still a little dark. So patch 0501 aims at 51 percent, and
uses the sensor's amplifier before the gain in the driver's table:

| Limit | Value | From |
|---|---|---|
| Amplifier, register 0xb6 | Steps 0 to 3: 1, 1.43, 1.99 and 2.86 times | Rockchip's [gc2375h.c](https://cgit.radix-linux.su/orangepi/linux-orangepi-5.10.y.git/trunk/drivers/media/i2c/gc2375h.c) (GPL-2.0) has this register for the same family. The strengths are what we expect of ours, not measured. Higher steps want other values in 0x20 and 0x22, so they are left out |
| Gain in the driver's own table | 1 to 6 times | |
| Both with the exposure | Twice the light of before | |

If the amplifier is stronger or weaker than that, or does nothing, the next picture
shows it and the rest makes up for it.

`python3 tests/camera-exposure.py` takes the file out of both patches and runs
it on a made-up sensor, from nearly no light to sunlight. It settles in every
scene and stays there, also when the sensor takes an exposure two pictures
late. A QR code is read in all of them. How the real sensor answers is for the
phone to show.

## Why the handset has its own

`camera-module.sh` refuses a kernel with `QCOM_IOMMU`, and the GPU and the
[video decoder](../../../docs/video-decoder.md) need that option. The reason
is real. The module turned the IOMMU's clocks on and off by itself, in a
register that the others share (`0x4500c` in the clock controller). Whoever
finished first would have switched them off under the other, and touching the
IOMMU without a clock hangs the phone.

Patch 0330 asks the kernel for those clocks instead, which counts their users.
The same goes for the camera's power switch, the core rail's level and the
memory bus. The other options on that list (`VIDEO_QCOM_CAMSS`, `I2C_QUP`,
`I2C_QCOM_CCI`, `ARM_SMMU`) only matter if the device tree has a node for
them on the camera's hardware, and it has none. `VIDEO_QCOM_CAMSS` is still
excluded, because it is another driver for the same hardware.

Pictures go to memory past the IOMMU, as before. Nothing in the device tree
describes the camera's IOMMU context, so Linux leaves it alone.

What didn't change: every other register write but the exposure's, and what
programs see, including `/sys/devices/platform/msm8905-cam`. What did: the
4 MB for a picture are only taken while the camera is open, and sensors of
another phone model are gone.

## Test on the phone

1. After boot, `lsmod` lists `msm8905_cam` and `/sys/class/video4linux/video*/name`
   says `msm8905-cam`. No sensor is touched yet.
2. Open the QR scanner. A live picture that is the right way up is a pass.
   `no known sensor, chip ID -5` in `dmesg` means the sensor didn't answer.
   If so, the first suspect is its supply. The original driver also turned on
   the sound chip's microphone supply, which `beatles.patch` took out.
3. Close it, open it again five times, then suspend and wake the phone.
4. With the GPU loaded (`modprobe msm`), run both at once for a minute. The
   phone must not hang when either one stops.
5. `openflip-speed camera` ([docs](../../../docs/speed.md#measure-it)). About 21 a
   second for the view is a pass. Then move the phone quickly in front of
   print: no picture may be torn, half old and half new.
6. Brightness, with either kernel. Each time give it two seconds to settle.
   - White paper with black print by a window, in a lit room in the evening,
     and under a dim lamp. Paper should look light grey to white and print
     black, and the picture should stop changing. A picture that keeps
     pumping means the sensor answers later than we thought.
   - From the lamp to a dark corner and back. It should follow both ways
     without going black or staying white.
   - A wall in one colour, then a white one. White should look about white.
     A green tint means the red and blue limit is too low.
   - A QR code on paper in each light, and one on another phone's screen in a
     dark room.
   - Dark stripes that roll over the picture under a lamp are the mains
     frequency. Note them, they aren't dealt with yet.
