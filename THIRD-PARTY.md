# Third-party code and licenses

OpenFlip's own code is [GPL-3.0-only](LICENSE). This page lists what comes from others.

## In this repository

| Files | From | License |
|---|---|---|
| [`native/rain.h`](native/rain.h), [`simulator/rain.js`](simulator/rain.js) | The screensaver of [OpenX6X00](https://github.com/Guru-RF/OpenX6X00), © 2026 Joeri Van Dooren ON6URE / Guru-RF, by way of [OX62](https://github.com/jabza/OX62) | GPL-3.0-only |
| [`simulator/fonts/rain.js`](simulator/fonts/rain.js) | Noto Sans CJK JP, © 2014-2021 Adobe | [OFL-1.1](simulator/fonts/RAIN-OFL.txt) |
| [`simulator/fonts/VT323-Regular.ttf`](simulator/fonts/VT323-Regular.ttf), `native/vt323_*.c` | [VT323](https://github.com/google/fonts/tree/main/ofl/vt323) | [OFL-1.1](simulator/fonts/OFL.txt) |
| [`simulator/fonts/ink.js`](simulator/fonts/ink.js), `native/ink_*.c` | Terminus Font, © 2020 Dimitar Toshkov Zhekov | [OFL-1.1](simulator/fonts/INK-OFL.txt) |
| [`board/nokia-beatles/cover-driver/`](board/nokia-beatles/cover-driver) | Linux kernel code | GPL-2.0, as each file states |
| [`board/nokia-beatles/gpu/`](board/nokia-beatles/gpu) | Linux patch adapted from [Bananarchy](https://code.luxferre.top/luxferre/bananarchy) | GPL-2.0-only |
| [`board/nokia-beatles/camera/`](board/nokia-beatles/camera), [`normal-loader/`](board/nokia-beatles/normal-loader), [`wpe-patches/`](board/nokia-beatles/wpe-patches) | Patches to Bananarchy's camera driver, lk2nd and Mesa | The license of the file each one changes |

## Downloaded by the build

Linux, [Buildroot](https://buildroot.org) and its packages, [LVGL](https://github.com/lvgl/lvgl), [quirc](https://github.com/dlbeer/quirc) and [WPE WebKit](https://github.com/jabza/webkit-wpe-arm32) are fetched at pinned versions and keep their own licenses. They aren't stored here.

OpenFlip contains no Nokia, Qualcomm or KaiOS firmware. The phone uses the radio firmware already on it.

## When you distribute an image

An image combines all of the above. Whoever publishes one must also offer the exact source it was built from, including WebKit and its changes, and include the license texts. `make legal-info` in Buildroot's output directory collects most of this. LVGL, quirc, the kernel and WebKit are built separately and have to be added.
