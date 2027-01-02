# Speed on the Nokia 2720 Flip

What the phone's parts can do, what we set, and how to measure it. Two
Cortex-A7 cores, 512 MB and a screen on a serial bus leave little to waste.

[Measured on a phone](#measured-on-a-phone) is what that page says. Everything else is
calculated, or counted in an emulator, and counted instructions aren't seconds.
Run [openflip-speed](#measure-it) before and after a change.

## What we set

| Part | Setting | Why |
| --- | --- | --- |
| Processor | At least 998 MHz while a screen is lit, free while dark ([lights.c](../native/device/lights.c)) | From its idle 100 MHz the kernel needed 29 ms on the phone to reach full speed after a rest, and 71 at worst. All steps up to 998 MHz run at one voltage, so the slow ones save little. The first version said 799 |
| Memory | Follows the processor: each speed asks for its own memory bandwidth | 19 MHz at the slowest step and 533 MHz at 998 MHz and above. A processor held at its slowest also has the slowest memory |
| Kernel's tick | 250 a second instead of 100 | A waiting program gets a busy processor after 4 ms instead of 10 |
| Processor's changes of speed | 3 ms apart at least ([10-power.dtso](../board/nokia-beatles/handset/dt/10-power.dtso)), and [no request to the power manager twice](../board/nokia-beatles/handset/patches/0110-icc-rpm-say-nothing-twice.patch) | Each one waits for answers about the memory's speed. With the camera on, that took 9% of a core |
| Buses inside the chip | The screen's bus and the storage say what they need ([50-bus-speeds.dtso](../board/nokia-beatles/handset/dt/50-bus-speeds.dtso)) | Ten seconds after the start the bus they use fell to 19 MHz, unless a cable was in |
| Screen's bus | 50 MHz instead of 25 and two pixels in a word, `screen_hz`, `screen_hz_bright` and `screen_pairs` ([why](#the-screens-bus)) | At 25 MHz a full picture takes 57 ms |
| Screen's memory | Cached ([patch](../board/nokia-beatles/handset/patches/0502-panel-mipi-dbi-cached-pictures.patch)) | The processor reads every picture once. On the phone that saved only about 0.3 ms |
| Screen's refresh | Pictures go out in step with the panel's refresh, `screen_sync` ([why](#shearing)) | What moved looked sheared |
| Programs, libraries and the kernel | In the processor's compact format, Thumb-2, and the libraries with NEON ([below](#smaller-programs)) | Buildroot and Linux take the format with 4 bytes for every instruction by default, and Buildroot leaves NEON out |
| Secure connections | Certificates read once, early and from one file, and ChaCha20 before AES ([below](#secure-connections)) | The first page waited for 121 certificates, which were taken apart twice |
| Browser | Compiled with clang for speed ([why](../webkit/README.md#the-compiler)) | 1.3 to 5.3 times fewer instructions to draw the same picture |
| The same | clang also knows from real pages what WebKit does most ([how](https://github.com/jabza/webkit-wpe-arm32/blob/main/arm32/docs/BROWSING.md)) | A long article takes 10% fewer instructions, a map 9%, and 9 MiB less of WebKit is in memory. On the phone the first page after a start came after 2.5 seconds instead of 2.8, and a page of photos and shadows needed 102 MiB at most instead of 109 and 133 |
| Browser's fonts | [A short list of rules](../native/web/fonts.conf) instead of Fontconfig's own | It goes through them for every font name, size and weight on a page. Opening Uber takes 18% fewer instructions (3,838 instead of 4,679 million in the page's process), and the same text is drawn |
| The same page again | A tool keeps its page's scripts as WebKit translated them, and its GPU programs ([how](web-tool-host.md)) | Opening a page again takes 33% fewer instructions for Uber (4,332 instead of 6,461 million in the page's process), 24% for YouTube and 20% for a map. Counted in an emulator |
| Films in pages | The list of GStreamer's parts is made [once after the start](../native/web/plugins.c), and a page reads it | Each page with a film opened all 29 parts to see what's in them: 14% of its instructions |
| A page that waits behind another screen | Its timers run once a second and its animations stand still | Both went on at full speed: a timer that wants to run 50 times a second did so 42 times |
| VP9 and VP8 in pages | FFmpeg decodes them instead of libvpx, which Buildroot builds without vector code ([recipe](../configs/wpe-playback.fragment)) | 243 million instructions instead of 977 for four seconds of VP9 in 426 x 240, 154 instead of 968 for VP8, and the same pictures. YouTube sends H.264, which the video chip takes |
| The system and the kernel | Packed with lz4 instead of zstd and xz ([why](#the-browsers-first-opening)) | Unpacking took most of the time of a program's first start. The first page after a start came after 1.2 seconds on the phone instead of 2.5 |
| Browser's files | Read once, half a minute after the start ([below](#the-browsers-first-opening)) | The first page needs half as long then |
| Browser's pictures | Drawn by the GPU, if it passes its [check](../board/nokia-beatles/gpu/README.md#in-the-browser) | Up to 100 times fewer instructions for photos and gradients, about half for text |
| Camera | Runs without stops, and the kernel makes the 240 x 320 view itself ([below](#the-camera)) | It was stopped and started for every picture |
| QR reader | On the second core, a quarter of the pixels first, and four looks a second at most | The view goes on meanwhile. Camera looks for codes all the time, and a look costs up to ten times what a view does |
| Compressed memory | 512 MiB, packed with zstd ([why](browser-memory.md)) | A large page has more room before anything must go |

Checked and left as it was: the kernel has no debugging on, decompresses on both
cores, checks the system's pages with NEON, and has DMA on the screen's and the
storage's bus. A stricter limit for a page's script heap changed nothing measurable.

## The screen's bus

The panel is a picture memory behind a serial bus. Its clock decides how long a
full picture takes. The bus also rests for two or three clocks behind every word,
which we found on the phone: at 25 MHz a picture took 57 ms instead of 49. So the
driver now puts two pixels into a word, for half as many rests.

| Clock | By the clock alone | One pixel a word | Two pixels a word |
| --- | --- | --- | --- |
| 25 MHz | 49 ms | 57 ms, measured | 53 ms |
| 40 MHz | 31 ms | 36 ms | 33 ms |
| 50 MHz | 25 ms | 28 ms | 27 ms |

The rest is calculated with 2.5 clocks. `screen_us` tells what a full picture
takes on a running phone.

Only changed rows are sent, so a line of text takes far less. Bananarchy found
50 MHz to work until the light gets brighter than step 10 of 14, and then the
picture was disturbed. So the driver has one clock for each side of that step. On
our phone the test picture looked clean at every clock, also at step 14, and only
50 MHz is quick enough for [whole pictures](#shearing). So that's the default for both.
33.3 and 40 MHz are new in the clock driver ([patch](../board/nokia-beatles/handset/patches/0500-gcc-msm8909-screen-bus-speeds.patch)).
An older kernel uses 50 MHz for both. The cover's panel keeps 25 MHz.

Try one on a running phone as root, until the next start:

```sh
cd /sys/module/panel_mipi_dbi/parameters
echo 40000000 > screen_hz_bright; echo N > screen_pairs; cat screen_us
```

To keep it, change the defaults in
[beatles-cover.inc](../board/nokia-beatles/cover-driver/beatles-cover.inc).

### Shearing

The panel shows its memory 62 times a second, whatever is being written to it. A
picture that took 57 ms was seen half old and half new three times over. On the
phone, moving the camera looked sheared. Now the driver sleeps until the panel's
sync signal and then until the refresh has passed the picture's first row. The
refresh runs ahead of it, and the next one can't catch up if the picture is over
within two refreshes. A part far down that's finished before the refresh gets there
goes out at once.

A full picture has 31 ms for that, and the camera's view 28. What was seen on
the phone, and what we calculate for the driver as it is now:

| Clock | Before | Now |
| --- | --- | --- |
| 50 MHz | The camera's view nearly whole, full pictures every 48 ms | Every picture whole, up to 31 a second |
| 40 MHz | A cut in the lowest tenth of the camera's view | The view just whole, a cut in the lowest sixth of a full picture |
| 25 MHz | The test's red bar broken a third of the way down | The same |

Two mistakes are behind that. The first version sent every picture right behind the
signal. The camera's view starts 28 rows down, so it got ahead of the refresh, which
overtook it near row 60. The second one waited for the right moment, but it took the
bus to be as quick as its clock, and the panel as slow as it was told to be: this one
doesn't listen to the command for its number of refreshes (`0xc6`). Now the driver
measures both while it works.

Fewer than 80 rows don't wait. A picture also goes out from a copy now, as the next
one was drawn into it on its way. The signal is GPIO24 by the board's own pin list
([40-screen.dtso](../board/nokia-beatles/handset/dt/40-screen.dtso)). If it never
comes, the kernel's log says `no sync signal from the panel`, and pictures go out at
once as before. [The test](../tests/cover-driver-routes.c) sends pictures at every
moment of a refresh, full ones and parts, and looks for seams. What's left is the sensor's own slant: it
reads a picture from one side to the other in 32 ms.

## Smaller programs

The processor knows two formats for the same instructions. Thumb-2 writes the common
ones in 2 bytes instead of 4. Less code is less to read from storage, to unpack and to
keep in memory, and more of it fits into the 32 KB next to the processor.
[`openflip_defconfig`](../configs/openflip_defconfig) and
[the handset's kernel](../board/nokia-beatles/handset/kernel.config) ask for it since
January 2027. WebKit had it before.

| | Before | Now |
| --- | --- | --- |
| The browser's folder, unpacked | 173 MB | 157 MB |
| The same, packed as in the image | 69.7 MB | 67.7 MB |
| Libraries in memory, page's process, a long article | 21.9 MiB | 19.3 MiB |
| The same, network process | 19.4 MiB | 16.5 MiB |
| The kernel's own code | 9.5 MB | 6.7 MB |
| Free memory after the kernel's start, both from QEMU with 392 MiB | 361 MiB | 364 MiB |

The browser's folder includes WebKit and fonts, which stay as they were. Pages needed
up to 1% fewer instructions, so the gain is the memory. Buildroot doesn't compile again
by itself when such a setting changes, so our scripts begin from an empty folder then.

## Secure connections

Before the first secure connection GnuTLS reads all certificates that the phone trusts.
On this processor that is a good part of a second, and it came while the page was waiting.

- They come from one file, not through p11-kit, and only once:
  [`external.mk`](../external.mk) and [a patch](../board/nokia-beatles/wpe-patches/glib-networking/2.90.1/0001-gnutls-share-one-trust-list.patch).
- glib-networking is the version of October 2026, set in
  [`versions.mk`](../configs/versions.mk). Buildroot's is from March 2023 and has
  known security holes.
- WebKit reads them beside its other work as soon as it starts, and asks for ChaCha20
  first. The chip has no instructions for AES.

Counted in QEMU, in million instructions of the network process, and in brackets those
on the thread that the page waits for:

| Until it's complete | Before | Now |
| --- | --- | --- |
| A small page from a server next door | 263 (253) | 158 (60) |
| A page with pictures from twelve hosts | 510 (424) | 285 (109) |
| Wikipedia's article on Manchester | 1,175 (866) | 858 (457) |

OpenSSL would need still less, but The Guardian answers a browser that connects with it
with "Forbidden". Of thirty well-known sites none refused ours.

## The browser's first opening

The browser's programs and libraries lie packed in the storage. A small page needs 32 to
38 MiB of them, packed. On the phone, with the system packed in two ways:

| The first picture of a small page | zstd | lz4 |
| --- | --- | --- |
| Nothing of the browser in memory | 2,498 and 2,502 ms | 1,221 ms |
| Its files read before | 1,031 and 1,034 ms | 767 ms |
| Opened again | 738 and 720 ms | 614 ms |
| Files, in a row | 31 MiB/s | 88 MiB/s |

So [web-early.sh](../board/nokia-beatles/handset/rootfs/usr/libexec/openflip/web-early.sh)
reads them once, half a minute after the start, when nothing else wants the processor.
That's 98 MiB, unpacked, in 1.7 seconds. Nobody misses that memory: the kernel
takes it back first when a program asks. With less than 200 MB free nothing is read.

With zstd nearly all of that was unpacking, as a test system lies in the phone's memory. So
the system is now packed with lz4. On the phone one core unpacks 229 MiB of it a second instead
of 43, which is 0.55 ms instead of 2.9 for the 128 KiB that the kernel reads at a time. That's
what a program waits for at its first start, and each time when memory is short and the kernel
has dropped it. The price is size: 109 MB instead of 86, also for each update. Reading the
additional 13 KB would only eat up the gain if the storage gave less than 6 MB a second.

The kernel itself is packed with lz4 as well, instead of xz: 6.6 MB instead of 4.5.

## The camera

The chip has a unit that makes finished pictures from a sensor's raw data, but
no driver we know of uses it on this phone, and the sensor's raw data is what
reaches memory. The processor does the rest. So the gains come from giving it
less to do, and from letting the camera work on while it does that. Drawing with
the GPU would add work: it can't read the raw data, and the picture still
has to go through the processor to the screen's serial bus.

The first kernel on the phone, without any of this, showed 3 to 4.5 pictures a second.
With it there were 15.7 indoors, and the processor was 36% busy on one core.

| For each picture | Before | Now |
| --- | --- | --- |
| Camera | Stop, start, expose, read out, and only then the next step | Runs on, next picture meanwhile |
| View, in million instructions | 25.5, from 800 x 600 in uncached memory | 4.5, straight from the sensor's rows |
| View while looking for a code | 33, then waiting for the reader | 9, on its own core |
| Reading a code of 33 modules | 46 | 6 if the small picture is enough, else 37 |
| Screen | Redrawn by the clock, every 66 or 80 ms | Redrawn when there's a new picture |

On a [simulated camera](../tests/camera-driver.py) with the sensor's timing the
driver brings 21.6 pictures a second instead of 8.9, and 15 in a dim room. That
is what the sensor's own table gives. The small picture alone is
enough for about 9 of 10 made-up codes of 29 modules from 7 pixels a module on,
and for half of the ones with 45 modules. A full look follows when it isn't.

## Measured on a phone

On 2 January 2027, with the camera's changes and the first two versions of the
screen's. `openflip-speed` from the phone's cable console:

| What | Result |
| --- | --- |
| Clock | 1,251 MHz |
| To nine tenths of full speed after a rest | 29 ms, 71 at worst. With our first lower limit of 799 MHz 42 and 74, so that limit only helps with the way there |
| Memory | 515 MiB/s to copy, 2,825 to fill, 149 ns for one random read |
| Compressed memory | 107 µs to put 4 KiB away, 36 µs to get them back. That was lz4. With [zstd](browser-memory.md) 364 and 99 |
| Camera's view | 15.7 pictures a second, 71 ms between two at worst |
| The same while looking for a code | 15.7 |
| Camera at 800 x 600 | 9.0 |

| Screen, brightness 10 | First version | With cached memory and a later start |
| --- | --- | --- |
| 25 MHz, not in step | 57.7 ms | 57.4 ms, 16.8 a second |
| 25 MHz | 65.0 ms | 64.8 ms, 14.9 |
| 33.3 MHz | 48.2 ms | 48.3 ms, 19.9 |
| 40 MHz | 48.2 ms | 48.1 ms, 19.9 |
| 50 MHz | 45.2 ms | 48.0 ms, 19.9 |

One core was 6 to 10% busy. The times in step with the panel are three or four times
16 ms, so that is a refresh, although the driver had set 59, 56 and 51 a second. And
the first row can't come from uncached memory, as it stayed when that went. It's the bus.

The speed limit in the first table is for a lit screen. The camera ran with the
phone's processor at 23% of both cores, and a good part of that was the thread that
changes the processor's speed.

## Measure it

```sh
cc="$WORK/rootfs/host/bin/arm-linux-gcc -std=c11 -O2 -static -s"
$cc native/probe/speed.c -o openflip-speed
python3 -c 'import json; print(json.dumps(open("tests/web/speed.html").read()))' > "$WORK/speed-page.h"
$cc -I"$WORK" native/probe/web-speed.c -o openflip-web-speed
```

Both are one file without libraries. Send them to the phone and run them there as
root from a cable console. [openflip-speed](../native/probe/speed.c) writes no file,
and it puts back every setting it changed. [openflip-web-speed](../native/probe/web-speed.c)
starts the installed browser with a page of its own and scrolls it, without the
screen and the network.

| Run | Shows |
| --- | --- |
| `openflip-speed` | Clock as measured, time to full speed after a rest with and without our lower limit, memory, compressed memory, the system's files and the storage itself. In a RAM test the files lie in memory, so only the last one says something about the storage. About 20 seconds |
| `openflip-speed camera` | Pictures a second, each for 5 seconds: the view alone, the view with a grey picture for codes each time, which Camera asks for four times a second, and large ones without and with the stops between them. It tells how bright they are, not what is on them |
| `openflip-speed screen` | A test picture for 5 seconds each: 50 MHz with two pixels in a word, as the phone has it, then with one, then the same at 40 MHz. First at brightness 10, then at 14. The white number is the clock in MHz, the yellow one the brightness. Then the shell's picture comes back |
| `openflip-web-speed` | The browser with the processor drawing, then with the GPU: how long until the page is there, from a key to its picture, the processor's time for it, pictures a second and memory. Close the browser first. `gpu` or `processor` behind it does only one |
| `openflip-web-speed start` | How long until the browser shows a small page, and how much each of its processes computed and read for it: first with nothing in memory, then again, then when only its files were read before. 15 seconds |
| `openflip-web-speed look effects.html FOLDER` | [One effect in each field](../tests/web/effects.html), such as blur, a shadow or a mask: how many pixels the GPU draws otherwise than the processor, alone and with settings that go around parts of its driver. The pictures stay in the folder. About three minutes |
| `openflip-web-speed look simd.html FOLDER processor` | [Four jobs](../tests/web/simd.html) in WebAssembly without and with SIMD, in milliseconds, as a picture in the folder |
| `openflip-gpu speed` | The same page's worth of layers, a film's picture and the way back to memory, each by the GPU and by the processor. Part of the browser's folder |
| `openflip-gpu programs` | Whether the GPU can run programs of all sizes. [One that is too long](../board/nokia-beatles/gpu/README.md#how-long-a-program-may-be) stops it |

Leave the shell running. Stopping it turns a test phone off. Press a key before the
second run, so that the screen stays lit.

**Look at the test picture.** A clock passes at a brightness if nothing flickers,
no line jumps and no speck shows in the fine checks, the four colour ramps and
the plain grey, and if the red bar stays upright and in one piece. Use the fastest that passes, and take one step less if in doubt:
a cold battery and another phone need some room.

`python3 -B tests/speed.py` tries all three on a PC, with a made-up screen and camera.

Without a cable, the kernel keeps the time at each processor speed in
`/sys/devices/system/cpu/cpufreq/policy0/stats/time_in_state`.
