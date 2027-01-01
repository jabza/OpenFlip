"""openflip-slot as RAUC's boot backend, on ordinary files."""
from dataclasses import replace
from hashlib import sha256
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
with patch.object(sys, 'path', [str(ROOT / 'scripts'), *sys.path]):
    import slot_store as sim

ROOT_WORD = f'openflip.root=7,{"a" * 64},{"b" * 64}'
V1, V2, V3 = 100000099, 100000199, 100000299


@unittest.skipUnless(sys.platform.startswith('linux'), 'Run the native tests in Linux or WSL')
class SlotControl(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(directory.cleanup)
        exe = Path(directory.name) / 'openflip-slot'
        source = ROOT / 'native/boot'
        subprocess.run([os.environ.get('CC', 'cc'), '-std=gnu11', '-D_FILE_OFFSET_BITS=64', '-Os',
                        '-Wall', '-Wextra', '-Werror', *(source / f'{name}.c' for name in
                        ('slotctl', 'slot', 'slot-root', 'sha256')), '-o', exe], check=True)
        cls.command = [*shlex.split(os.environ.get('SLOT_RUNNER', '')), exe]

    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.dir = Path(directory.name)
        first = self.payload(0, V1)
        self.write(sim.State(1, V1, 0, sim.ABSENT, 0, (first, None)))
        self.boot_as('a', V1)

    def payload(self, slot, release, version=None):
        """Put two images in a slot, with RAUC's record of them."""
        data = [b'ANDROID!' + os.urandom(9000), b'hsqs' + os.urandom(3 * 4096 - 4)]
        groups = []
        for kind, name, raw in zip(('boot', 'rootfs'), ('boot', 'root'), data):
            (self.dir / f'{name}-{"ab"[slot]}').write_bytes(raw + bytes(8192))
            groups.append(f'[slot.{kind}.{slot}]\nbundle.version={version}\nbundle.hash=feed\n'
                          f'status=ok\nsha256={sha256(raw).hexdigest()}\nsize={len(raw)}\n')
        (self.dir / 'status').write_text('[slot.other.0]\nstatus=bad\n\n' + '\n'.join(groups))
        return (release, *map(len, data), *(sha256(raw).digest() for raw in data))

    def write(self, state):
        raw = state.encode()
        (self.dir / 'state').write_bytes(raw.ljust(sim.MIB, b'\0') + raw.ljust(sim.MIB, b'\0'))

    def state(self):
        raw = (self.dir / 'state').read_bytes()
        copies = raw[:512], raw[sim.MIB:sim.MIB + 512]
        self.assertEqual(*copies)
        return sim.State.decode(copies[0])

    def boot_as(self, slot, release, trial=None):
        words = f'quiet {ROOT_WORD} openflip.slot={slot} openflip.release={release}'
        (self.dir / 'cmdline').write_text(words + (f' openflip.trial={trial}' if trial else '') + '\n')

    def run_slot(self, *args, ok=True):
        run = subprocess.run([*self.command, '--slots', self.dir, '--rauc-status', self.dir / 'status',
                              '--cmdline', self.dir / 'cmdline', *args], capture_output=True, text=True)
        self.assertEqual(run.returncode, 0 if ok else 1, run.stderr)
        return run.stdout.strip()

    def update(self, version='1.0.1', release=V2):
        pair = self.payload(1, release, version)
        self.run_slot('set-state', 'B', 'bad')
        self.run_slot('set-primary', 'B')
        return pair

    def test_install_trial_and_confirm(self):
        self.assertEqual(self.run_slot('get-current'), 'A')
        self.assertEqual(self.run_slot('get-primary'), 'A')
        self.assertEqual(self.run_slot('get-state', 'B'), 'bad')
        pair = self.update()
        scheduled = self.state()
        self.assertEqual(scheduled, sim.State(2, V2, 0, 1, 2, (scheduled.slots[0], pair)))
        self.assertEqual(self.run_slot('get-primary'), 'B')
        self.assertEqual(self.run_slot('get-state', 'B'), 'good')
        # Still on A. Nothing may confirm B before the loader has charged a try.
        self.run_slot('set-state', 'B', 'good', ok=False)
        charged = replace(scheduled, generation=3, remaining=1)
        self.write(charged)
        for slot, release, trial in (('b', V2, None), ('b', V2, 2), ('b', V1, 3), ('a', V1, None)):
            self.boot_as(slot, release, trial)
            self.run_slot('set-state', 'B', 'good', ok=False)
        self.assertEqual(self.state(), charged)
        self.boot_as('b', V2, 3)
        self.assertIn('trial=1\n', self.run_slot('status'))
        # During a trial the confirmed slot is the only way back.
        self.run_slot('set-state', 'A', 'bad', ok=False)
        self.run_slot('set-state', 'B', 'bad', ok=False)
        self.run_slot('confirm', '0')
        self.assertEqual(self.state(), replace(charged, generation=4, confirmed=1,
                                               pending=sim.ABSENT, remaining=0))
        self.assertIn('trial=0\n', self.run_slot('status'))  # though the word is still there
        self.run_slot('set-state', 'B', 'good')  # repeating it changes nothing
        self.assertEqual(self.state().generation, 4)

    def test_rejects_old_repeated_or_malformed_versions(self):
        for version in ('1.0.0', '1.0.0-rc.9', '0.9.9', '1.0', '1.0.1-beta', '01.0.1', '1.0.1000'):
            with self.subTest(version=version):
                self.payload(1, V2, version)
                self.run_slot('set-primary', 'B', ok=False)
                self.assertEqual(self.state().pending, sim.ABSENT)
        rolled_back = replace(self.state(), generation=5, highest=V2)
        self.write(rolled_back)
        self.assertIn('rolled_back=1', self.run_slot('status'))
        self.payload(1, V2, '1.0.1')
        self.run_slot('set-primary', 'B', ok=False)
        self.payload(1, V3, '1.0.2')
        self.run_slot('set-primary', 'B')

    def test_rejects_a_slot_that_differs_from_the_bundle(self):
        for name in ('boot-b', 'root-b'):
            self.payload(1, V2, '1.0.1')
            raw = bytearray((self.dir / name).read_bytes())
            raw[5000] ^= 1
            (self.dir / name).write_bytes(raw)
            self.run_slot('set-primary', 'B', ok=False)
        self.payload(1, V2, '1.0.1')
        text = (self.dir / 'status').read_text()
        for old, new in (('bundle.hash=feed', 'bundle.hash=beef'), ('status=ok', 'status=pending'),
                         ('bundle.version=1.0.1', 'bundle.version=1.0.2')):
            (self.dir / 'status').write_text(text.replace(old, new, 1))
            self.run_slot('set-primary', 'B', ok=False)
        self.assertEqual(self.state().generation, 1)

    def test_replace_or_drop_an_update_before_it_starts(self):
        self.update()
        self.payload(1, V3, '1.0.2')
        self.run_slot('set-primary', 'B', ok=False)  # RAUC always marks it bad first
        self.update('1.0.2', V3)
        self.assertEqual(self.state().highest, V3)
        self.run_slot('set-primary', 'A')
        self.assertEqual(self.state().pending, sim.ABSENT)

    def test_rescue_boot_cannot_confirm(self):
        (self.dir / 'cmdline').write_text('quiet rdinit=/init\n')
        self.run_slot('get-current', ok=False)
        self.run_slot('set-state', 'A', 'good', ok=False)
        self.assertIn('running=-', self.run_slot('status'))

    def test_release_order_matches_the_bundle_tool(self):
        versions = ['0.9.9', '1.0.0-rc.1', '1.0.0-rc.98', '1.0.0', '1.0.1', '1.1.0', '9999.999.999']
        numbers = [int(self.run_slot('release', version)) for version in versions]
        self.assertEqual(numbers, sorted(set(numbers)))
        for version in ('', 'v1.0.0', '1.0.0-rc.0', '1.0.0-rc.99', '1.0.0 ', '1..0', '10000.0.0'):
            self.run_slot('release', version, ok=False)


if __name__ == '__main__':
    unittest.main()
