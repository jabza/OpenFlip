"""Compare the C boot plan to the disposable Python A/B simulator."""
from dataclasses import replace
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zlib

ROOT = Path(__file__).resolve().parents[1]
with patch.object(sys, 'path', [str(ROOT / 'scripts'), *sys.path]):
    import slot_store as sim

# Test-only verifier. The Python model checks the actual synthetic payloads.
DRIVER = r"""
#include "slot.h"
#include <inttypes.h>
#include <stdio.h>

static bool verified(void *ctx, unsigned i, const struct slot_pair *pair)
{
    return i < 2 && pair->release && (*(unsigned *)ctx & (1u << i));
}

int main(void)
{
    unsigned mask = getchar();
    uint8_t a[SLOT_RECORD_BYTES], b[SLOT_RECORD_BYTES];
    size_t n = fread(a, 1, sizeof a, stdin);
    size_t m = fread(b, 1, sizeof b, stdin);
    struct slot_record s;
    enum slot_action action = slot_plan(a, n, b, m, mask == 255 ? NULL : verified, &mask, &s);
    if (action == SLOT_RECOVERY)
        return s.confirmed != SLOT_ABSENT || s.pending != SLOT_ABSENT;
    const char *label = action == SLOT_CONFIRMED ? "confirmed" :
                        action == SLOT_PUBLISH_ATTEMPT ? "attempt" :
                        action == SLOT_PUBLISH_ROLLBACK ? "rollback" : "invalid";
    printf("%s %"PRIu64" %"PRIu64" %d %d %d", label, s.generation, s.highest,
           s.confirmed, s.pending, s.remaining);
    for (unsigned i = 0; i < 2; ++i) {
        const struct slot_pair *p = &s.slots[i];
        printf(" %"PRIu64" %"PRIu32" %"PRIu32" ", p->release, p->boot_bytes, p->root_bytes);
        for (unsigned j = 0; j < 32; ++j) printf("%02x", (unsigned)p->boot_sha256[j]);
        for (unsigned j = 0; j < 32; ++j) printf("%02x", (unsigned)p->root_sha256[j]);
    }
    return 0;
}
"""


def expected(action, state):
    fields = [action, state.generation, state.highest, state.confirmed, state.pending, state.remaining]
    for pair in state.slots:
        version, boot, root, bh, rh = pair or (0, 0, 0, bytes(32), bytes(32))
        fields.extend([version, boot, root, (bh + rh).hex()])
    return ' '.join(map(str, fields))


@unittest.skipUnless(sys.platform.startswith('linux'), 'Run the native tests in Linux or WSL')
class SlotReader(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(directory.cleanup)
        exe = Path(directory.name) / 'slot-reader'
        source = ROOT / 'native/boot'
        subprocess.run([os.environ.get('CC', 'cc'), '-std=c11', '-Os', '-Wall', '-Wextra',
                        '-Werror', '-pedantic', '-I', source, source / 'slot.c', '-x', 'c', '-',
                        '-o', exe], input=DRIVER.encode('ascii'), check=True)
        cls.command = [*shlex.split(os.environ.get('SLOT_RUNNER', '')), exe]

    def plan(self, a, b=b'', mask=3):
        return subprocess.check_output(self.command, input=bytes([mask]) + a + b,
                                       timeout=10).decode('ascii')

    def compare(self, store):
        raw = [store._disk.read(sim.address('state', i, 0, sim.SECTOR), sim.SECTOR)
               for i in range(2)]
        state = store.state()
        mask = sum(1 << i for i, pair in enumerate(state.slots) if pair and store._valid(i, pair))
        result = self.plan(*raw, mask)
        try:
            boot = store.boot()
        except sim.RecoveryRequired:
            self.assertEqual(result, '')
            return
        action = 'attempt' if boot.trial else 'rollback' if state.pending != sim.ABSENT else 'confirmed'
        self.assertEqual(result, expected(action, store.state()))
        return boot

    def test_trial_confirm_alternate_exhaust_and_corrupt(self):
        with sim.SlotStore(compact=True) as store:
            self.compare(store)
            store.install(2)
            store.confirm(self.compare(store), healthy=True)
            self.compare(store)
            store.install(3)
            for _ in range(3):
                self.compare(store)
            store.install(4)
            store.corrupt('root', 0)
            self.compare(store)
            store.install(5)
            store.corrupt('boot', 1)
            self.compare(store)

    def test_power_cuts_at_each_record_publication(self):
        for phase in ('schedule', 'attempt', 'rollback', 'confirm'):
            for cut in ('first.torn', 'first', 'mirror.torn', 'mirror'):
                with self.subTest(phase=phase, cut=cut), sim.SlotStore(compact=True) as store:
                    if phase != 'schedule':
                        store.install(2)
                    if phase == 'rollback':
                        store.boot()
                        store.boot()
                    if phase == 'confirm':
                        token = store.boot()
                    point = f'{phase}.{cut}'
                    with self.assertRaises(sim.PowerLoss):
                        if phase == 'schedule':
                            store.install(2, cut=point)
                        elif phase == 'confirm':
                            store.confirm(token, healthy=True, cut=point)
                        else:
                            store.boot(cut=point)
                    self.compare(store)

    def test_ambiguous_missing_and_exhausted(self):
        with sim.SlotStore(compact=True) as store:
            first = store.state()
            a = first.encode()
            self.assertEqual(self.plan(a, replace(first, highest=2).encode()), '')
            self.assertEqual(self.plan(a, mask=255), '')
            self.assertEqual(self.plan(a[:511]), '')
            self.assertEqual(self.plan(bytes(sim.SECTOR), a), expected('confirmed', first))
            store.install(2)
            exhausted = replace(store.state(), generation=sim.MAX_UINT64).encode()
            self.assertEqual(self.plan(a, exhausted), '')
            self.assertEqual(self.plan(exhausted, a), '')

    def test_unsigned_counters_exact_boundaries_and_stale_pending(self):
        old = (1, 8, 4, bytes(range(32)), bytes(range(32, 64)))
        new = (sim.MAX_UINT64, 99 * sim.MIB, 400 * sim.MIB, old[4], old[3])
        state = sim.State(1 << 63, new[0], 1, 0, 2, (new, old))
        raw = state.encode()
        self.assertEqual(sim.State.decode(raw), state)
        charged = replace(state, generation=state.generation + 1, remaining=1)
        self.assertEqual(self.plan(raw, raw), expected('attempt', charged))
        for invalid in (replace(state, slots=(old, old)), replace(state, highest=1, slots=(old, old)),
                        replace(state, remaining=3), replace(state, pending=2)):
            with self.assertRaises(ValueError):
                sim.State.decode(invalid.encode())
            self.assertEqual(self.plan(invalid.encode()), '')

    def test_noncanonical_data_and_bad_crc(self):
        with sim.SlotStore(compact=True) as store:
            good = store.state()
        a = good.encode()
        newer = replace(good, generation=2)
        broken = [replace(newer, **change).encode() for change in
                  ({'generation': 0}, {'highest': 0}, {'pending': 0}, {'pending': 1},
                   {'confirmed': 1}, {'remaining': 1}, {'remaining': 3})]
        for field, invalid in ((1, 7), (1, 99 * sim.MIB + 1), (2, 3), (2, 400 * sim.MIB + 1)):
            pair = list(newer.slots[0])
            pair[field] = invalid
            broken.append(replace(newer, slots=(tuple(pair), None)).encode())
        for index in (7, sim.HEADER.size + sim.SLOT.size + 9, sim.SECTOR - 5):
            body = bytearray(newer.encode()[:-4])
            body[index] = 1
            broken.append(body + zlib.crc32(body).to_bytes(4, 'little'))
        broken.append(newer.encode()[:-4] + bytes(4))
        for b in broken:
            with self.assertRaises(ValueError):
                sim.State.decode(b)
            self.assertEqual(self.plan(a, b), expected('confirmed', good))
            self.assertEqual(self.plan(b, b), '')


if __name__ == '__main__':
    unittest.main()
