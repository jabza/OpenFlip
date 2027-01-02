# Offline QR reader

`decoder.h` accepts a grayscale byte plane with optional row padding. Dimensions
must be at least 21 pixels and at most 1,280 on each axis, with at most 921,600
pixels per frame. A single detected symbol with a nonempty decoded payload returns
1. No match or multiple detected symbols return 0. Invalid arguments and camera
errors return -1. Treat the result as untrusted bytes and use its explicit length.

Open the camera only for a user-requested scan or preview. The V4L2 reader checks
sysfs before opening a video node. It accepts the Nokia rear camera, Qualcomm
CAMSS VFE capture nodes and primary UVC video nodes. It requires one
contiguous buffer per frame, including on the V4L2 multi-planar API. It reads
luma from grayscale, planar or semiplanar YUV, or packed 4:2:2 formats. Polling
waits at most 100 ms per call, with zero for a nonblocking UI loop. The latest
preview is tightly packed and borrowed until the next step or close.

The Nokia 2720 path requires the [msm8905-cam module](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/src/msm8905-cam).
It checks the platform parent, video name, index, device numbers and V4L2
identity. The module reports ready even while capture can block, so a worker
handles sensor startup, capture and QR decoding on demand. Closing waits for
any in-flight capture. A single mapped RGB24 buffer feeds a clockwise rotation
from 800 × 600 to 600 × 800 grayscale for QR, plus a 240 × 320 RGB565 view.
The scanner shows that view in colour, brightened towards a mid-grey average.
Decoding uses the sensor's own levels. Passing NULL to `qr_camera_step` skips
decoding and leaves the view as captured for `qr_camera_color`. Missing
hardware returns unavailable. Hardware operation
still needs verification.

The decoder does no network or file I/O. The camera keeps its preview in RAM.
Never log or save frames or payloads. Clear the result and any derived secrets
after use. A Wi-Fi result requires confirmation before joining. The parser in
`wifi.h` handles the [ZXing Wi-Fi format](https://github.com/zxing/zxing/wiki/Barcode-Contents#wi-fi-network-config-android-ios-11)
for broadcast networks with a printable ASCII SSID of 1–32 bytes and a
passphrase of 8–63 bytes. Fields may come in any order. Unknown fields and text
without a key, such as the admin password on some router labels, are skipped
and never stored. A missing or unfamiliar security label is treated as WPA2.
A refused code shows its reason, never its contents.
The RAM client still requires RSN with PSK and CCMP. Hidden, open, enterprise
and WPA3-only networks are unsupported there.

**Scan code** in Tools and **Scan QR code** in Settings, Wi-Fi join through the
phone's own Wi-Fi service, so they also take open and hidden networks and names in any language
(`qr_wifi_read_for` with `any`). WEP and company logins stay unsupported.

## Building and testing

From the repository root in the prepared Ubuntu WSL environment, fetch the
source once and run the offline tests.

```sh
export WORK=/mnt/wsl/openflip-build/work
bash scripts/qr-build.sh "$WORK" --fetch
python3 -B tests/qr-decoder-wifi.py
python3 -B tests/qr-decoder.py
```

The source archive stays in the real SDK work directory. The offline command
`bash scripts/qr-build.sh "$WORK" "$OUT"` puts `libquirc.a`, `quirc.h` and
`quirc.LICENSE` in the chosen build output. Ship the license with the binary.
The native build links the archive before `-lm`.

The host test covers malformed records and secret clearing. The Cortex-A7
QEMU test uses the existing LVGL QR generator to create synthetic frames, a
simulated V4L2 stream and the real decoder. Neither test uses a camera,
network or user credentials.

## Decoder provenance

The build pins Daniel Beer's [quirc](https://github.com/dlbeer/quirc/tree/92ebeb5430247769c13c7836e6855fd75b75c850)
at commit `92ebeb5430247769c13c7836e6855fd75b75c850` under the
[ISC license](https://github.com/dlbeer/quirc/blob/92ebeb5430247769c13c7836e6855fd75b75c850/LICENSE).
The codeload tarball has SHA-256
`8a4e32f6bcc16486529080e1fcb77ebebb4c66d55da61829bd976f8f3521822b`.
The build checks the digest before extracting the license, headers and four
library translation units. It runs no upstream build scripts.
