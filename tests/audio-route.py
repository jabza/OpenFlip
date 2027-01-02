"""Checks the sound service on this computer, without a sound card.

    python3 -B tests/audio-route.py

Needs gcc, libasound2-dev and libsystemd-dev. The whole path, with the phone's
drivers and alsa-lib mixing for real, runs in tests/audio-guest.py."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[1]
AUDIO = REPO / "native/device/audio.c"
CONF = REPO / "board/nokia-beatles/handset/rootfs/etc/asound.conf"
CC = ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-O1", "-g"]

# Each takes one safeguard out of audio.c. The routing test has to notice.
BREAK = {
    "the last of a ring tone follows to the ear": ("if (answered) drain();", ""),
    "the old output stays on": ("set_all(all_off);", ""),
    "media goes on under a call": ("call ? 0 : soft(DEVICE_MEDIA, SOFT_MAX)", "soft(DEVICE_MEDIA, SOFT_MAX)"),
    "a call over the internet sounds after its end": ("if (!call || !audio.chat) control(CALL_CONTROL, NULL, 0);", ""),
    "a ring is loud at the ear": ("output == DEVICE_SPEAKER ? RING_IN_CALL : RING_AT_EAR", "RING_IN_CALL"),
    "the microphone opens while muted": ("if (!audio.muted) control", "control"),
    "the earpiece is too loud": ("[DEVICE_EARPIECE] = {70, 54, 84}", "[DEVICE_EARPIECE] = {72, 54, 84}"),
    "the headphones are too loud": ("[DEVICE_HEADSET]  = {78, 48, 80}", "[DEVICE_HEADSET]  = {78, 48, 84}"),
}


class AudioTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix="openflip-audio-")
        self.addCleanup(folder.cleanup)
        self.tmp = Path(folder.name)

    def routing(self, source, *flags):
        for folder in ("tests", "native/device"):
            (self.tmp / folder).mkdir(parents=True, exist_ok=True)
        for name in ("internal.h", "module.h", "client.h"):
            (self.tmp / "native/device" / name).write_text((REPO / "native/device" / name).read_text())
        (self.tmp / "native/device/audio.c").write_text(source)
        (self.tmp / "tests/audio-route.c").write_text((REPO / "tests/audio-route.c").read_text())
        subprocess.run([*CC, *flags, self.tmp / "tests/audio-route.c", "-o", self.tmp / "route"], check=True)
        return subprocess.run([self.tmp / "route"], capture_output=True, text=True)

    def test_builds(self):
        subprocess.run([*CC, "-O2", "-c", AUDIO, "-o", self.tmp / "audio.o"], check=True)

    def test_routing(self):
        done = self.routing(AUDIO.read_text(), "-fsanitize=address,undefined")
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn("OPENFLIP_AUDIO_ROUTE_OK", done.stdout)

    def test_routing_test_notices(self):
        source = AUDIO.read_text()
        for what, (old, new) in BREAK.items():
            with self.subTest(what):
                self.assertEqual(source.count(old), 1)
                self.assertNotEqual(self.routing(source.replace(old, new), "-O0", "-w").returncode, 0)

    def test_configuration(self):
        """alsa-lib accepts asound.conf, and audio.c makes the same volume controls."""
        (self.tmp / "names.c").write_text("""#define _GNU_SOURCE
            #include <alsa/asoundlib.h>
            int main(void) {
                void **hints;
                snd_config_t *conf;
                if (snd_config_update() < 0 || snd_config_search(snd_config, "pcm.openflip_mix.slave.pcm", &conf) < 0) return 1;
                if (snd_device_name_hint(-1, "pcm", &hints) < 0) return 2;
                for (void **h = hints; *h; h++) puts(snd_device_name_get_hint(*h, "NAME"));
                return 0;
            }""")
        subprocess.run([*CC, self.tmp / "names.c", "-lasound", "-o", self.tmp / "names"], check=True)
        out = subprocess.run([self.tmp / "names"], capture_output=True, text=True, check=True,
                             env=dict(os.environ, ALSA_CONFIG_PATH=f"/usr/share/alsa/alsa.conf:{CONF}"))
        self.assertEqual(out.stderr, "")
        self.assertLessEqual({"default", "ring", "call"}, set(out.stdout.split()))

        source, conf = AUDIO.read_text(), CONF.read_text()
        controls = re.findall(r'control \{ name "([^"]+)" card (\w+) \}', conf)
        self.assertEqual(controls, [(re.search(rf'#define {name}_CONTROL "(.*)"', source)[1], "msm8916") for name in ("MEDIA", "RING", "CALL")])
        low, high = (int(n) for n in re.search(r"LOW = (-\d+), HIGH = (-\d+)", source).groups())
        self.assertEqual([float(n) * 100 for n in re.findall(r"m(?:in|ax)_dB (\S+)", conf)], [low, high] * 3)
        top = int(re.search(r"SOFT_MAX = (\d+)", source)[1])
        self.assertEqual(re.findall(r"resolution (\d+)", conf), [str(top + 1)] * 3)
        for frames in re.findall(r"(?:period|buffer)_size (\d+)", conf):
            self.assertEqual(int(frames) % 480, 0)  # q6asm-dai refuses anything else
        self.assertEqual(len(set(re.findall(r"ipc_key (\d+)", conf))), 2)


if __name__ == "__main__":
    unittest.main()
