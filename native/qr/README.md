# Offline QR reader

`decoder.h` accepts a grayscale byte plane with optional row padding. Dimensions
must be at least 21 pixels and at most 1,280 on each axis, with at most 921,600
pixels per frame. A single detected symbol with a nonempty decoded payload returns
1. No match or multiple detected symbols return 0. Invalid arguments and camera
errors return -1. Treat the result as untrusted bytes and use its explicit length.

Open the camera only for a user-requested scan. The V4L2 reader checks sysfs
before opening a video node. It accepts Qualcomm CAMSS VFE capture nodes and
primary UVC video nodes. It requires a working streaming interface and one
contiguous buffer per frame, including on the V4L2 multi-planar API. It reads
luma from grayscale, planar or semiplanar YUV, or packed 4:2:2 formats. Polling
waits at most 100 ms per call, with zero for a nonblocking UI loop. The latest
preview is tightly packed and borrowed until the next step or close.

The tested Nokia 2720 build has `CONFIG_MEDIA_SUPPORT` disabled. Its current
device tree lacks a working camera sensor pipeline. This build returns camera
unavailable. The phone still needs kernel support, sensor wiring in the device
tree and a configured media graph before an on-device scan can work.

The decoder does no network or file I/O. The camera keeps its preview in RAM.
Never log or save frames or payloads. Clear the result and any derived secrets
after use. A Wi-Fi result requires confirmation before joining. The parser in
`wifi.h` handles the [ZXing Wi-Fi format](https://github.com/zxing/zxing/wiki/Barcode-Contents#wi-fi-network-config-android-ios-11)
for broadcast networks with a printable ASCII SSID of 1–32 bytes and a
passphrase of 8–63 bytes. It accepts WPA, WPA2, WPA-PSK and WPA2-PSK labels.
The RAM client still requires RSN with PSK and CCMP. Hidden, open, enterprise
and WPA3-only networks are unsupported.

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
