# Speed on the Nokia 2720 Flip

What the phone's parts can do, what we set, and how to measure it. Two
Cortex-A7 cores, 512 MB and a screen on a serial bus leave little to waste.

**Nothing here has been timed on the phone yet.** Counted instructions come from
an emulator and aren't seconds. Run [openflip-speed](#measure-it) before and after.

## What we set

| Part | Setting | Why |
| --- | --- | --- |
| Processor | At least 799 MHz while a screen is lit, free while dark ([lights.c](../native/device/lights.c)) | From its idle 100 MHz the kernel needs about 0.1 s, as calculated, to reach that speed after a key. All steps up to 998 MHz run at one voltage, so the slow ones save little |
| Memory | Follows the processor: each speed asks for its own memory bandwidth | 19 MHz at the slowest step and 533 MHz at 998 MHz and above. A processor held at its slowest also has the slowest memory |
| Kernel's tick | 250 a second instead of 100 | A waiting program gets a busy processor after 4 ms instead of 10 |
| Screen's bus | `screen_hz` and `screen_hz_bright`, both 25 MHz until somebody has looked at the faster ones | At 25 MHz a full picture takes 49 ms, so more than 20 a second can't be shown |
| Screen's refresh | Pictures go out right behind the panel's sync signal, `screen_sync` ([why](#shearing)) | What moved looked sheared |
| Browser | Compiled with clang for speed ([why](../webkit/README.md#the-compiler)) | 1.3 to 5.3 times fewer instructions to draw the same picture |
| Browser's pictures | Drawn by the GPU, if it passes its [check](../board/nokia-beatles/gpu/README.md#in-the-browser) | Up to 100 times fewer instructions for photos and gradients, about half for text |
| Camera | Runs without stops, and the kernel makes the 240 x 320 view itself ([below](#the-camera)) | It was stopped and started for every picture |
| QR reader | On the second core, a quarter of the pixels first | The view goes on meanwhile |
| Compressed memory | 256 MiB of LZ4 | A large page has more room before anything must go |

Checked and left as it was: the kernel has no debugging on, decompresses on both
cores, checks the system's pages with NEON, and has DMA on the screen's and the
storage's bus. Of the 300 MiB that WhatsApp's page took on a PC, the script heap
was 55 to 77 MiB, and a stricter limit for it changed nothing measurable.

## The screen's bus

The panel is a picture memory behind a serial bus. Its clock decides how long a
full picture takes:

| Clock | Full picture | At most |
| --- | --- | --- |
| 25 MHz | 49 ms | 20 a second |
| 33.3 MHz | 37 ms | 27 |
| 40 MHz | 31 ms | 32 |
| 50 MHz | 25 ms | 40 |

Only changed rows are sent, so a line of text takes far less. Bananarchy found
50 MHz to work until the light gets brighter than step 10 of 14, and then the
picture was disturbed. So the driver has one clock for each side of that step.
33.3 and 40 MHz are new in the clock driver ([patch](../board/nokia-beatles/handset/patches/0500-gcc-msm8909-screen-bus-speeds.patch)).
An older kernel uses 50 MHz for both. The cover's panel keeps 25 MHz.

Try one on a running phone as root, until the next start:

```sh
cd /sys/module/panel_mipi_dbi/parameters
echo 40000000 > screen_hz; echo 33333333 > screen_hz_bright
```

To keep it, change the two defaults in
[beatles-cover.inc](../board/nokia-beatles/cover-driver/beatles-cover.inc).

### Shearing

The panel shows its memory 60 times a second, whatever is being written to it. A
picture that took 49 ms was seen half old and half new three times over. On the
phone, moving the camera looked sheared. Now the driver sleeps until the panel's
sync signal and sends the picture right behind it. The refresh runs ahead of it,
and the next one can't catch up if the picture is over within two refreshes, 33 ms.

| Clock | Sent in step | Seen |
| --- | --- | --- |
| 40 and 50 MHz | 31 and 25 ms | Every picture whole, up to 30 a second |
| 33.3 MHz | 37 ms. The panel then refreshes 51 times a second, so there are 39 | Every picture whole, up to 25 |
| 25 MHz | 49 ms | Still a seam, lower down and for one refresh |

Fewer than 80 rows don't wait. A picture also goes out from a copy now, as the next
one was drawn into it on its way. The signal is GPIO24 by the board's own pin list
([40-screen.dtso](../board/nokia-beatles/handset/dt/40-screen.dtso)). If it never
comes, the kernel's log says `no sync signal from the panel`, and pictures go out at
once as before. [The test](../tests/cover-driver-routes.c) sends pictures at every
moment of a refresh and looks for seams. What's left is the sensor's own slant: it
reads a picture from one side to the other in 32 ms.

## The camera

The chip has a unit that makes finished pictures from a sensor's raw data, but
no driver we know of uses it on this phone, and the sensor's raw data is what
reaches memory. The processor does the rest. So the gains come from giving it
less to do, and from letting the camera work on while it does that. Drawing with
the GPU would add work: it can't read the raw data, and the picture still
has to go through the processor to the screen's serial bus.

The first kernel on the phone, without any of this, showed about 3 pictures a second.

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
| `openflip-speed` | Clock as measured, time to full speed after a rest with and without our lower limit, memory, compressed memory and storage. About 15 seconds |
| `openflip-speed camera` | Pictures a second, each for 5 seconds: as the Camera page uses it, as the QR scanner does, and large ones without and with the stops between them. It tells how bright they are, not what is on them |
| `openflip-speed screen` | A test picture for 5 seconds without the sync and then with it at each clock, first at brightness 10, then at 14. The white number is the clock in MHz, the yellow one the brightness. Then the shell's picture comes back |
| `openflip-web-speed` | The browser with the processor drawing, then with the GPU: how long until the page is there, from a key to its picture, the processor's time for it, pictures a second and memory. Close the browser first. `gpu` or `processor` behind it does only one |
| `openflip-gpu speed` | The same page's worth of layers, a film's picture and the way back to memory, each by the GPU and by the processor. Part of the browser's folder |

Leave the shell running. Stopping it turns a test phone off. Press a key before the
second run, so that the screen stays lit.

**Look at the test picture.** A clock passes at a brightness if nothing flickers,
no line jumps and no speck shows in the fine checks, the four colour ramps and
the plain grey, and if the red bar stays upright and in one piece. Use the fastest that passes, and take one step less if in doubt:
a cold battery and another phone need some room.

`python3 -B tests/speed.py` tries all three on a PC, with a made-up screen and camera.

Without a cable, the kernel keeps the time at each processor speed in
`/sys/devices/system/cpu/cpufreq/policy0/stats/time_in_state`.
