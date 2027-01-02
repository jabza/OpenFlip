"""What phone-check.sh hears: its tones and its ear, with a made-up loudspeaker
and microphone. python3 -B tests/phone-check-sound.py"""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

CHECK = Path(__file__).resolve().parents[1] / "board/nokia-beatles/handset/rootfs-test/usr/libexec/openflip/phone-check.sh"
# The recording begins before the tone and ends after it. A tenth of the tone arrives,
# a strained loudspeaker cuts it off at STRAIN, and there is a hum of 50 Hz and an offset.
TOOLS = {
    "arecord": """#!/usr/bin/env python3
import array, math, os, sys, time
while not os.path.exists("silent") and not os.path.exists("played"): time.sleep(0.01)
time.sleep(0.05)
tone = array.array("h", open("played", "rb").read())[::2] if os.path.exists("played") else []
strain = int(os.environ["STRAIN"])
out = array.array("h", (int(200 + 20 * math.sin(i * math.tau / 960)) for i in range(96000)))
for i, v in enumerate(tone): out[20000 + i] += max(-strain, min(strain, v // 10))
open(sys.argv[-1], "wb").write(out.tobytes())
""",
    "aplay": """#!/bin/sh
for file; do :; done
cp "$file" now && mv now played
""",
    "xxd": """#!/usr/bin/env python3
import sys
sys.stdout.buffer.write(bytes.fromhex(sys.stdin.read()))
"""}


class Sound(unittest.TestCase):
    def hear(self, hertz, strain=30000, device="default"):
        with tempfile.TemporaryDirectory(prefix="openflip-sound-") as folder:
            for name, text in TOOLS.items():
                Path(folder, name).write_text(text)
                Path(folder, name).chmod(0o755)
            if device == "quiet":
                Path(folder, "silent").touch()
            text = CHECK.read_text()
            functions = text[text.index("# limit SECONDS"):text.index("\nbad=")] + "\n" + text[text.index("WAVE="):text.index("\npartitions()")]
            script = functions.replace("/run/", folder + "/") + f'\nsay() {{ echo "$*"; }}\nlisten {device} {hertz}\necho "$h1 $h2 $h3 $all"\n'
            done = subprocess.run(["sh", "-c", script], cwd=folder, capture_output=True, text=True, timeout=60, check=True,
                                  env=dict(os.environ, PATH=f"{folder}:{os.environ['PATH']}", STRAIN=str(strain)))
            self.assertEqual(done.stderr, "")
            return [float(n) for n in done.stdout.split()]

    def test_a_clean_tone(self):
        for hertz in (300, 1000, 8000):
            h1, h2, h3, all_ = self.hear(hertz)
            self.assertAlmostEqual(h1, 800 / 2 ** .5 / 32.768, delta=0.2)     # a tenth of 12 dB below full
            self.assertLess(h2 + h3, 0.3)
            self.assertAlmostEqual(all_, h1, delta=0.2)

    def test_a_strained_one(self):
        h1, h2, h3, _ = self.hear(1000, strain=400)
        self.assertGreater(h3, h1 / 10)
        self.assertLess(h2, 0.2)

    def test_silence(self):
        h1, _, _, all_ = self.hear(1000, device="quiet")
        self.assertLess(h1, 0.2)
        self.assertAlmostEqual(all_, 20 / 2 ** .5 / 32.768, delta=0.1)


if __name__ == "__main__":
    unittest.main()
