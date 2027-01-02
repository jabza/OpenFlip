# Third-party code and licenses

OpenFlip's own code is [GPL-3.0-only](LICENSE). This page lists what comes from others.

## In this repository

| Files | From | License |
|---|---|---|
| [`native/rain.h`](native/rain.h) | The screensaver of [OpenX6X00](https://github.com/Guru-RF/OpenX6X00), © 2026 Joeri Van Dooren ON6URE / Guru-RF, by way of [OX62](https://github.com/jabza/OX62) | GPL-3.0-only |
| [`simulator/fonts/VT323-Regular.ttf`](simulator/fonts/VT323-Regular.ttf), `native/vt323_18.c` | [VT323](https://github.com/google/fonts/tree/main/ofl/vt323) | [OFL-1.1](simulator/fonts/OFL.txt) |
| `native/ui/ui_ink_*.c` | Terminus Font, © 2020 Dimitar Toshkov Zhekov | OFL-1.1, [its terms](native/ui/LICENSES.md) |
| `native/ui/ui_sans_*.c` | [Inter](https://github.com/rsms/inter) | OFL-1.1, [its terms](native/ui/LICENSES.md) |
| `native/ui/ui_emoji_*.c` | [Noto Emoji](https://github.com/googlefonts/noto-emoji), drawn small by [`scripts/emoji.py`](scripts/emoji.py) | OFL-1.1, [its terms](native/ui/LICENSES.md) |
| `native/ui/ui_pixel_*.c` | [Pixelarticons](https://github.com/halfmage/pixelarticons) | MIT, [its terms](native/ui/LICENSES.md) |
| `native/ui/ui_line_*.c` | [Lucide](https://github.com/lucide-icons/lucide) and [Simple Icons](https://github.com/simple-icons/simple-icons) | ISC and CC0-1.0, [its terms](native/ui/LICENSES.md) |
| `native/words-en.c` | The English word lists of [Android's keyboard](https://android.googlesource.com/platform/packages/inputmethods/LatinIME/), © 2014 The Android Open Source Project, shortened by [`scripts/words.py`](scripts/words.py) | Apache-2.0, [its terms](native/words-en.LICENSE.txt) |
| [`native/stations-gb.h`](native/stations-gb.h) | Stations of Great Britain from [table 1410](https://dataportal.orr.gov.uk/statistics/usage/estimates-of-station-usage/) of the Office of Rail and Road, shortened by [`scripts/stations.py`](scripts/stations.py) | [Open Government Licence v3.0](https://www.nationalarchives.gov.uk/doc/open-government-licence/version/3/) |
| [`native/web/cookie-notices.txt`](native/web/cookie-notices.txt) | The [EasyList Cookie List](https://easylist.to/), © The EasyList authors, and the cookie notices of the [uBlock filters](https://github.com/uBlockOrigin/uAssets), © The uBlock Origin authors, shortened by [`scripts/cookie-notices.py`](scripts/cookie-notices.py) | GPL-3.0-or-later. The first also CC-BY-SA-3.0-or-later |
| [`native/web/app-banners.txt`](native/web/app-banners.txt) | The Mobile App Banners list of the [AdGuard filters](https://github.com/AdguardTeam/AdguardFilters), © AdGuard Software Ltd and contributors, shortened by [`scripts/app-banners.py`](scripts/app-banners.py) | GPL-3.0 |
| [`board/nokia-beatles/cover-driver/`](board/nokia-beatles/cover-driver) | Linux kernel code | GPL-2.0, as each file states |
| [`board/nokia-beatles/gpu/`](board/nokia-beatles/gpu) | Linux patch adapted from [Bananarchy](https://code.luxferre.top/luxferre/bananarchy) | GPL-2.0-only |
| [`board/nokia-beatles/handset/patches/`](board/nokia-beatles/handset/patches) | Linux patches. Those of others come from the Linux mailing lists, [msm8916-mainline](https://github.com/msm8916-mainline/linux), [msm89x7-mainline](https://github.com/msm89x7-mainline/linux), [Freedreno](https://gitlab.freedesktop.org/freedreno) and [Bananarchy](https://code.luxferre.top/luxferre/bananarchy). Each names its author and where it's from | GPL-2.0, as each changed file states |
| [`board/nokia-beatles/camera/`](board/nokia-beatles/camera), [`normal-loader/`](board/nokia-beatles/normal-loader), [`wpe-patches/`](board/nokia-beatles/wpe-patches) | Patches to Bananarchy's camera driver, lk2nd and Mesa | The license of the file each one changes |

## Downloaded by the build

Linux, [Buildroot](https://buildroot.org) and its packages, [LVGL](https://github.com/lvgl/lvgl), [quirc](https://github.com/dlbeer/quirc) and [WPE WebKit](https://github.com/jabza/webkit-wpe-arm32) are fetched at pinned versions and keep their own licenses. They aren't stored here.

[`openflip-media`](docs/media.md) is MuPDF, libwebp and FFmpeg with files of ours around them, so the program as a whole is under the AGPL, as section 13 of the GPL-3.0 allows. [`scripts/media-build.sh`](scripts/media-build.sh) pins them. An image contains it, and the shell only talks to it over a socket.

| Part | From | License |
|---|---|---|
| MuPDF 1.28.7 | © [Artifex Software](https://mupdf.com) | AGPL-3.0-or-later |
| Inside it: FreeType | © The FreeType Project | FTL or GPL-2.0 |
| jbig2dec | © Artifex Software | AGPL-3.0-or-later |
| libjpeg | © Thomas G. Lane, Guido Vollbeding. This software is based in part on the work of the Independent JPEG Group | [IJG](https://spdx.org/licenses/IJG.html) |
| OpenJPEG | © Its authors | BSD-2-Clause |
| zlib | © Jean-loup Gailly and Mark Adler | Zlib |
| HarfBuzz | © Google and [its other authors](https://github.com/harfbuzz/harfbuzz/blob/main/COPYING) | [Old MIT](https://spdx.org/licenses/MIT-Modern-Variant.html) |
| Gumbo | © Google | Apache-2.0 |
| cmark-gfm | © John MacFarlane, GitHub and [others](https://github.com/github/cmark-gfm/blob/master/COPYING) | BSD-2-Clause and MIT |
| The fonts that a PDF may take for granted | Copyright 2016 by (URW)++ Design & Development | OFL-1.1 |
| Character tables | © Adobe | BSD-3-Clause |
| libwebp 1.6.0 | © [Google](https://chromium.googlesource.com/webm/libwebp) | BSD-3-Clause |
| FFmpeg 9.0.3, only its decoders and what goes with them | © [The FFmpeg developers](https://ffmpeg.org) | LGPL-2.1-or-later. Built without its GPL parts |

These licences cover the code and no patents. In some countries others hold patents on H.264, HEVC (also in HEIC photos) and some kinds of AAC, and ask for a licence from whoever sells or spreads a decoder. Whoever distributes an image has to find out what applies there. A decoder that isn't wanted comes out of the lists in [`scripts/media-build.sh`](scripts/media-build.sh), and such files then say that they can't be opened.

[Messages](docs/messages.md) has three programs of ours around the libraries of Signal and Telegram. The two with Signal's libraries are under the AGPL-3.0-only as a whole, as section 13 of the GPL-3.0 allows. The shell only talks to them over a socket.

| Part | From | License |
|---|---|---|
| In `openflip-talk`: [libsignal](https://github.com/signalapp/libsignal) 0.108.2 and its [ratchet](https://github.com/signalapp/SparsePostQuantumRatchet) | © Signal Messenger, LLC | AGPL-3.0-only |
| [libsignal-service-rs](https://github.com/whisperfish/libsignal-service-rs), with [our patches](native/talk/service/patches) | © Its authors, of [Whisperfish](https://gitlab.com/whisperfish/whisperfish) | AGPL-3.0-only |
| In `openflip-telegram`: [TDLib](https://github.com/tdlib/td) 1.8.73, with [our patch](native/talk/telegram/tdlib.patch) | © Aliaksei Levin and Arseny Smirnov | BSL-1.0 |
| In `openflip-calls`: [RingRTC](https://github.com/signalapp/ringrtc) 2.79.0, with [our patch](native/talk/calls/patches) | © Signal Messenger, LLC | AGPL-3.0-only |
| [tgcalls](https://github.com/TelegramMessenger/tgcalls) | © Its authors, of Telegram | LGPL-3.0 |
| [WebRTC](https://github.com/signalapp/webrtc), Signal's version, with [our patch](native/talk/calls/telegram/webrtc.patch) | © The WebRTC project authors | BSD-3-Clause, and [those of its parts](https://github.com/signalapp/webrtc/blob/main/LICENSE): Abseil, BoringSSL, dav1d, libsrtp, libvpx, libyuv, Opus and others |

About 400 smaller Rust libraries come with them. [Two](native/talk/service/Cargo.lock) [files](native/talk/calls/Cargo.lock) name each one with its digest. Nearly all are under MIT, Apache-2.0 or both. The others:

| Libraries | License |
|---|---|
| Symphonia, which reads sounds and films, and hpke-rs | MPL-2.0 |
| ring, rustls-webpki, untrusted | ISC and Apache-2.0 |
| asn1, curve25519-dalek, ed25519-dalek, x25519-dalek, ogg, subtle | BSD-3-Clause |
| jpeg-encoder | MIT or Apache-2.0, and [IJG](https://spdx.org/licenses/IJG.html) |
| ICU4X, yoke, zerofrom, unicode-ident and the like | Unicode-3.0 |
| foldhash, zlib-rs | Zlib |

Films are written with x264 (GPL-2.0-or-later) and vo-aacenc (Apache-2.0), which are packages of Buildroot.

Signal and Telegram are marks of their owners, who have nothing to do with this program.

The browser's ad blocker reads one table made from the filter lists in Debian's package of [uBlock Origin](https://github.com/gorhill/uBlock) ([`scripts/web-blocklist.py`](scripts/web-blocklist.py)). An image that has the browser contains it.

| List | From | License |
|---|---|---|
| uBlock filters | © The uBlock Origin authors, Raymond Hill | GPL-3.0-or-later |
| EasyList and EasyPrivacy | © [The EasyList authors](https://easylist.to/) | GPL-3.0-or-later or CC-BY-SA-3.0-or-later |
| URLhaus filter | [malware-filter](https://gitlab.com/malware-filter/urlhaus-filter), with data of abuse.ch | CC0-1.0 |

An image that has the browser also contains `a300_pm4.fw` and `a300_pfp.fw`, the program of the GPU's own small processor. They come from [linux-firmware](https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/tree/qcom), © Qualcomm Technologies, whose `LICENSE.qcom` lets everybody pass them on unchanged and lies beside them in the image. [`scripts/gpu-firmware.py`](scripts/gpu-firmware.py) fetches them.

OpenFlip contains no other firmware of Nokia, Qualcomm or KaiOS. The phone uses the radio firmware already on it.

## Fetched by the phone

[Spotify](docs/spotify.md) plays with Spotify Soloist, © Spotify AB, which isn't free software. Its owner's phone fetches it from Spotify at the setup, with the licences of its parts. [Spotify's terms](https://developer.spotify.com/terms) forbid passing it on: never put it, or anybody's key for it, into this repository, an image or a release. [`native/spotify/pulse.c`](native/spotify/pulse.c) has the names and numbers of PulseAudio's interface and none of its code.

## When you distribute an image

An image combines all of the above. Whoever publishes one must also offer the exact source it was built from, including WebKit and its changes, and include the license texts. `make legal-info` in Buildroot's output directory collects most of this. LVGL, quirc, MuPDF, libwebp, FFmpeg, the libraries of Messages, the kernel and WebKit are built separately and have to be added, which [`scripts/release-sources.sh`](scripts/release-sources.sh) does.
