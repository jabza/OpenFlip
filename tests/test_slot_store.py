"""Power-cut tests use only newly created regular files and synthetic data."""
from dataclasses import replace
import os
from pathlib import Path
import runpy
import stat
import subprocess
import sys
import unittest
from unittest.mock import patch

SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts'
with patch.object(sys, 'path', [str(SCRIPTS), *sys.path]):
    import slot_store as sim

# Reuse the public-map GPT parser against a synthetic disk, never a backup.
gpt = runpy.run_path(str(SCRIPTS / 'verify-phone-backup.py'))
CUTS = ('first.torn', 'first', 'mirror.torn', 'mirror')


class TestSlotStore(unittest.TestCase):
    def test_layout_and_limits(self):
        expected = {'root': ((234, 634), 400), 'state': ((1034, 1035), 1),
                    'boot': ((1036, 1135), 99)}
        for kind, (starts, size) in expected.items():
            for slot, base in enumerate(starts):
                self.assertEqual(sim.REGIONS[kind, slot], (base * sim.MIB, size * sim.MIB))
                limit = sim.SECTOR if kind == 'state' else size * sim.MIB
                self.assertEqual(sim.address(kind, slot, limit-1, 1), base * sim.MIB + limit-1)
                for offset, n in ((-1, 1), (0, 0), (0, limit+1), (limit, 1), (1 << 65, 1)):
                    with self.assertRaises(ValueError):
                        sim.address(kind, slot, offset, n)
        for kind, slot in (('boot', -1), ('root', 2), ('modem', 0), ('recovery', 0), ('userdata', 1)):
            with self.assertRaises(ValueError):
                sim.address(kind, slot, 0, 1)

    @unittest.skipUnless(sys.platform.startswith('linux'), 'Linux sparse-file geometry')
    def test_sparse_file_and_real_gpt_parser(self):
        with sim.SlotStore() as store:
            disk = store._disk
            fd = disk.file.fileno()
            self.assertTrue(stat.S_ISREG(os.fstat(fd).st_mode))
            self.assertEqual(os.fstat(fd).st_size, sim.DISK_BYTES)
            self.assertEqual(gpt['check_gpt'](disk.file), gpt['stock_layout']())
            store.install(2)
            store.confirm(store.boot(), healthy=True)
            store.install(3)
            store.corrupt('root', 0)
            self.assertEqual(store.boot().release, 2)
            self.assertEqual(gpt['check_gpt'](disk.file), gpt['stock_layout']())
            self.assertEqual(disk.snapshot(), disk.original)
            self.assertLess(os.fstat(fd).st_blocks * 512, 16 * sim.MIB)
        self.assertTrue(disk.file.closed)

    def test_compact_mapping_crosses_page_without_large_allocation(self):
        with sim.SlotStore(compact=True) as store:
            store.install(2, boot_size=sim.CHUNK+1, root_size=sim.CHUNK*2+3)
            self.assertTrue(store.boot().trial)
            store.corrupt('root', 1, sim.CHUNK*2+2)
            self.assertEqual(store.boot().slot, 0)
            self.assertLess(os.fstat(store._disk.file.fileno()).st_size, 8 * sim.MIB)

    def test_validation_precedes_data_writes(self):
        with sim.SlotStore() as store, patch.object(store._disk, 'write') as write:
            for options in (dict(root_size=0), dict(boot_size=7), dict(root_size=400*sim.MIB+1),
                            dict(boot_size=99*sim.MIB+1), dict(root_size=1 << 70)):
                with self.assertRaises(ValueError):
                    store.install(2, **options)
            for version in (0, 1, 1 << 64, 1.5):
                with self.assertRaises(ValueError):
                    store.install(version)
            write.assert_not_called()

    def test_every_update_write_stays_in_inactive_pair_or_state(self):
        with sim.SlotStore() as store:
            disk = store._disk
            put = disk._put
            allowed = [(sim.PARTITIONS['cache'][0] + i * sim.MIB, sim.SECTOR) for i in (0, 1)]
            allowed.extend((sim.REGIONS['boot', 1], sim.REGIONS['root', 1]))

            def checked_put(position, data):
                self.assertTrue(any(base <= position and position + len(data) <= base + size
                                    for base, size in allowed))
                put(position, data)

            with patch.object(disk, '_put', checked_put):
                store.install(2)
                store.boot()
                store.confirm(store.boot(), healthy=True)
            self.assertEqual(disk.snapshot(), disk.original)

    def test_generation_cannot_wrap_halfway_through_trial(self):
        with sim.SlotStore() as store:
            record = replace(store.state(), generation=sim.MAX_UINT64-3)
            for i in (0, 1):
                store._disk.write('state', i, 0, record.encode())
            with patch.object(store._disk, 'write') as write, self.assertRaises(ValueError):
                store.install(2)
            write.assert_not_called()

    def test_two_attempts_then_suppress_failed_version(self):
        with sim.SlotStore() as store:
            store.install(2)
            self.assertEqual(store.state().remaining, 2)
            for left in (1, 0):
                token = store.boot()
                self.assertEqual((token.slot, token.release, token.trial), (1, 2, True))
                self.assertEqual([rec.remaining for rec in store._records()], [left, left])
                # Losing either newest copy after handoff cannot restore an attempt.
                store.corrupt('state', left)
            self.assertEqual(store.boot().slot, 0)
            self.assertEqual(store.state().pending, sim.ABSENT)
            with self.assertRaises(ValueError):
                store.install(2)
            store.install(3)
            self.assertEqual(store.boot().release, 3)

    def test_confirmation_must_match_live_trial_and_health(self):
        with sim.SlotStore() as store:
            store.install(2)
            one = store.boot()
            with self.assertRaises(ValueError):
                store.confirm(one, healthy=False)
            with self.assertRaises(ValueError):
                store.install(3)
            two = store.boot()
            for stale in (one, replace(two)):
                with self.assertRaises(ValueError):
                    store.confirm(stale, healthy=True)
            store.confirm(two, healthy=True)
            self.assertEqual([store.boot().slot for _ in range(3)], [1, 1, 1])
            store.install(3)
            self.assertEqual(store.state().pending, 0)
            store.confirm(store.boot(), healthy=True)
            self.assertEqual(store.boot().release, 3)

    def test_power_cut_during_staging(self):
        for cut in ('boot.torn', 'boot', 'root.torn', 'root'):
            with self.subTest(cut=cut), sim.SlotStore() as store:
                original = store.state()
                with self.assertRaises(sim.PowerLoss):
                    store.install(2, root_size=sim.CHUNK+1, cut=cut)
                self.assertEqual(store.state(), original)
                self.assertEqual(store.boot().slot, 0)
                store.install(2)
                self.assertTrue(store.boot().trial)

    def test_power_cut_at_every_state_transition(self):
        for phase in ('schedule', 'attempt', 'rollback', 'confirm'):
            for point in CUTS:
                cut = f'{phase}.{point}'
                with self.subTest(cut=cut), sim.SlotStore() as store:
                    if phase != 'schedule':
                        store.install(2)
                    if phase == 'rollback':
                        store.boot()
                        store.boot()
                    if phase == 'confirm':
                        token = store.boot()
                    old = store.state()
                    with self.assertRaises(sim.PowerLoss):
                        if phase == 'schedule':
                            store.install(2, cut=cut)
                        elif phase == 'confirm':
                            store.confirm(token, healthy=True, cut=cut)
                        else:
                            store.boot(cut=cut)
                    committed = point != 'first.torn'
                    self.assertEqual(store.state().generation, old.generation + int(committed))
                    if phase == 'attempt':
                        self.assertEqual(store.state().remaining, 2 - int(committed))
                    if phase == 'confirm':
                        with self.assertRaises(ValueError):
                            store.confirm(token, healthy=True)
                    next_boot = store.boot()
                    if phase == 'rollback' or (phase == 'schedule' and not committed):
                        self.assertEqual(next_boot.slot, 0)
                    else:
                        self.assertEqual(next_boot.slot, 1)
                        self.assertEqual(next_boot.trial, phase != 'confirm' or not committed)

    def test_corruption_before_during_and_after_trial(self):
        for kind in ('boot', 'root'):
            with self.subTest(kind=kind), sim.SlotStore() as store:
                store.install(2)
                store.corrupt(kind, 1, 32)
                self.assertEqual(store.boot().release, 1)
                store.install(3)
                token = store.boot()
                store.corrupt(kind, 1)
                with self.assertRaises(ValueError):
                    store.confirm(token, healthy=True)
                self.assertEqual(store.boot().release, 1)
                store.corrupt(kind, 0)
                with self.assertRaises(sim.RecoveryRequired):
                    store.boot()

    def test_corruption_during_staging_prevents_scheduling(self):
        with sim.SlotStore() as store:
            write = store._disk.write

            def damage(kind, slot, offset, data):
                if kind == 'boot':
                    data = bytes([data[0] ^ 1]) + data[1:]
                write(kind, slot, offset, data)

            with patch.object(store._disk, 'write', damage), self.assertRaises(ValueError):
                store.install(2)
            self.assertEqual(store.state().pending, sim.ABSENT)
            self.assertEqual(store.boot().release, 1)

    def test_sole_valid_record_survives_next_torn_write(self):
        with sim.SlotStore() as store:
            store.corrupt('state', 1)
            with self.assertRaises(sim.PowerLoss):
                store.install(2, cut='schedule.first.torn')
            self.assertEqual(store.boot().slot, 0)
            store.corrupt('state', 0)
            with self.assertRaises(sim.RecoveryRequired):
                store.boot()

    def test_conflicting_generations_and_invalid_semantics(self):
        with sim.SlotStore() as store:
            state = store.state()
            # Correct CRC does not make an impossible layout or attempt count valid.
            bad_size = list(state.slots[0])
            bad_size[2] = 400 * sim.MIB + 1
            for invalid in (replace(state, remaining=3), replace(state, pending=0),
                            replace(state, slots=(tuple(bad_size), None))):
                with self.assertRaises(ValueError):
                    sim.State.decode(invalid.encode())
            store._disk.write('state', 1, 0, replace(state, highest=3).encode())
            with self.assertRaises(sim.RecoveryRequired):
                store.boot()

    def test_cli_rejects_custom_target(self):
        result = subprocess.run([sys.executable, str(SCRIPTS / 'slot_store.py'), '--image', 'test.img'],
                                capture_output=True)
        self.assertEqual(result.returncode, 2)


if __name__ == '__main__':
    unittest.main()
