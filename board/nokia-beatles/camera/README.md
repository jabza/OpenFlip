# Rear camera

The camera is a V4L2 device with 800 × 600 RGB24 pictures. There are two
builds of the same driver, both from the
[Bananarchy project](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/src/msm8905-cam/msm8905-cam.c)
(GPL-2.0-only):

| Kernel | Driver |
|---|---|
| Handset | `msm8905-cam`, built with the kernel by [patch 0330](../handset/patches/0330-nokia-2720-rear-camera.patch). It loads by itself. |
| RAM tests | The module that `scripts/camera-module.sh` makes with [beatles.patch](beatles.patch) |

The handset one is untested on the phone.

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

What didn't change: every other register write, the picture itself, and what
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
