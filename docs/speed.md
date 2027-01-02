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
| Browser | Compiled with clang for speed ([why](../webkit/README.md#the-compiler)) | 1.3 to 5.3 times fewer instructions to draw the same picture |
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

## Measure it

```sh
$WORK/rootfs/host/bin/arm-linux-gcc -std=c11 -O2 -static -s native/probe/speed.c -o openflip-speed
```

[openflip-speed](../native/probe/speed.c) is one file without libraries. Send it
to the phone and run it there as root from a cable console. It writes no file,
and it puts back every setting it changed.

| Run | Shows |
| --- | --- |
| `openflip-speed` | Clock as measured, time to full speed after a rest with and without our lower limit, memory, compressed memory and storage. About 15 seconds |
| `openflip-speed screen` | A test picture for 5 seconds at each clock, first at brightness 10, then at 14. The white number is the clock in MHz, the yellow one the brightness. Then the shell's picture comes back |

Leave the shell running. Stopping it turns a test phone off. Press a key before the
second run, so that the screen stays lit.

**Look at the test picture.** A clock passes at a brightness if nothing flickers,
no line jumps and no speck shows in the fine checks, the four colour ramps and
the plain grey. Use the fastest that passes, and take one step less if in doubt:
a cold battery and another phone need some room.

`python3 -B tests/speed.py` tries both on a PC, the second with a made-up screen.

Without a cable, the kernel keeps the time at each processor speed in
`/sys/devices/system/cpu/cpufreq/policy0/stats/time_in_state`.
