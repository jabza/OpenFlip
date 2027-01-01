"""Run the loader's own slot code against a disposable disk image.

The shim replaces only lk2nd's eMMC, partition and PMIC calls. Power cuts stop
the process inside a record write, leaving any prefix of the new bytes."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
with patch.object(sys, 'path', [str(ROOT / 'scripts'), *sys.path]):
    import slot_store as sim

SHIM = r"""
#pragma once
#include <stdint.h>
#include <stdbool.h>
#define INVALID_PTN -1
#define CRITICAL 0
#define INFO 1
#define PON_PSHOLD_HARD_RESET 7
#include <stdio.h>
#define dprintf(level, ...) ((void)(level), fprintf(stderr, __VA_ARGS__))
int partition_get_index(const char *);
uint64_t partition_get_offset(int);
uint64_t partition_get_size(int);
uint32_t mmc_get_device_blocksize(void);
uint32_t mmc_read(uint64_t, uint32_t *, uint32_t);
uint32_t mmc_write(uint64_t, uint32_t, void *);
void *target_get_scratch_address(void);
unsigned target_get_max_flash_size(void);
void udelay(unsigned);
void pm8x41_reg_write(uint32_t, uint8_t);
"""
HEADERS = ('debug.h', 'mmc.h', 'partition_parser.h', 'platform/timer.h', 'pm8x41.h',
           'pm8x41_hw.h', 'target.h')
MAIN = r"""
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "shim.h"
#include "openflip-slot.h"
static int disk, writes, cut, torn, broken;
static uint64_t cache, system_start, cache_size;
static uint8_t pmic[16];
static uint8_t scratch[32 << 20] __attribute__((aligned(64)));
int partition_get_index(const char *n) { return !strcmp(n, "system") ? 0 : !strcmp(n, "cache") ? 1 : -1; }
uint64_t partition_get_offset(int i) { return i ? cache : system_start; }
uint64_t partition_get_size(int i) { return i ? cache_size : 800ull << 20; }
uint32_t mmc_get_device_blocksize(void) { return 512; }
uint32_t mmc_read(uint64_t at, uint32_t *out, uint32_t n)
{
    if (at % 512 || n % 512) abort();
    if (broken == 2 && at == cache + (1 << 20)) return 0;   /* as lk2nd does when the data phase fails */
    return pread(disk, out, n, at) != n;
}
uint32_t mmc_write(uint64_t at, uint32_t n, void *in)
{
    if (n != 512 || (at != cache && at != cache + (1 << 20))) abort();
    if (broken == 1) return 1;
    if (broken == 2 && at != cache) return 0;
    if (++writes == cut) {
        if (pwrite(disk, in, torn, at) != torn) abort();
        exit(9);
    }
    return pwrite(disk, in, n, at) != n;
}
void *target_get_scratch_address(void) { return scratch; }
unsigned target_get_max_flash_size(void) { return sizeof scratch; }
void udelay(unsigned n) { (void)n; }
void pm8x41_reg_write(uint32_t a, uint8_t v) { pmic[a - 0x850] = v; }
int main(int argc, char **argv)
{
    struct openflip_slot slot;
    if (argc != 8) return 2;
    disk = open(argv[1], O_RDWR);
    system_start = strtoull(argv[2], 0, 10);
    cache = strtoull(argv[3], 0, 10);
    cache_size = strtoull(argv[4], 0, 10);
    cut = atoi(argv[5]);
    torn = atoi(argv[6]);
    broken = atoi(argv[7]);
    if (!openflip_slot(&slot)) return pmic[7] ? 3 : 1;
    /* Hard reset type, enabled, 60 seconds and freshly petted. */
    if (pmic[4] != 60 || pmic[6] != 7 || pmic[7] != 0x80 || pmic[8] != 1) return 3;
    printf("%llu%s", (unsigned long long)slot.offset, slot.cmdline);
    return 0;
}
"""


@unittest.skipUnless(sys.platform.startswith('linux'), 'Run the native tests in Linux or WSL')
class LoaderSlot(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(directory.cleanup)
        cls.exe = compile_loader(Path(directory.name))

    def boot(self, store, *, cut=0, torn=0, broken=0, cache_size=200 * sim.MIB):
        path = f'/proc/{os.getpid()}/fd/{store._disk.file.fileno()}'
        store._disk.sync()
        system, cache = (sim.PARTITIONS[name][0] for name in ('system', 'cache'))
        run = subprocess.run([self.exe, path, *map(str, (system, cache, cache_size, cut, torn, broken))],
                             capture_output=True, text=True, timeout=20)
        self.assertIn(run.returncode, (0, 1, 9), run.stderr)
        if run.returncode:
            return {1: 'rescue', 9: 'cut'}[run.returncode]
        offset, *words = run.stdout.split()
        result = dict(word.removeprefix('openflip.').split('=') for word in words)
        slot = 'ab'.index(result['slot'])
        self.assertEqual(int(offset), sim.address('boot', slot, 0, 1))
        self.assertEqual(int(result['release']), store.state().slots[slot][0])
        return slot, result.get('trial')

    def test_trials_rollback_and_confirmation(self):
        with sim.SlotStore() as store:
            self.assertEqual(self.boot(store), (0, None))
            store.install(2)
            self.assertEqual(self.boot(store), (1, '3'))
            self.assertEqual(self.boot(store), (1, '4'))
            self.assertEqual(self.boot(store), (0, None))
            state = store.state()
            self.assertEqual((state.pending, state.highest), (sim.ABSENT, 2))
            self.assertEqual(list(store._records()), [state, state])
            store.install(3)
            self.assertEqual(self.boot(store)[0], 1)
            token = sim.Boot(1, 3, store.state().generation, True)
            store._running = token
            store.confirm(token, healthy=True)
            self.assertEqual(self.boot(store), (1, None))

    def test_damaged_images(self):
        with sim.SlotStore() as store:
            store.install(2)
            store.corrupt('boot', 1, 8000)
            self.assertEqual(self.boot(store), (0, None))
            store.corrupt('boot', 0, 8000)
            self.assertEqual(self.boot(store), 'rescue')

    def test_missing_records_or_wrong_layout_use_rescue(self):
        with sim.SlotStore() as store:
            self.assertEqual(self.boot(store, cache_size=199 * sim.MIB), 'rescue')
            store.corrupt('state', 0)
            self.assertEqual(self.boot(store), (0, None))
            store.corrupt('state', 1)
            self.assertEqual(self.boot(store), 'rescue')

    def test_no_trial_without_a_saved_attempt(self):
        with sim.SlotStore() as store:
            store.install(2)
            for _ in range(4):
                self.assertEqual(self.boot(store, broken=1), (0, None))
            self.assertEqual(store.state().remaining, 2)

    def test_a_copy_that_fails_silently_is_not_saved(self):
        with sim.SlotStore() as store:
            store.install(2)
            self.assertEqual(self.boot(store, broken=2), (0, None))
            self.assertEqual(self.boot(store), (1, '3'))

    def test_power_cut_in_each_write_never_adds_an_attempt(self):
        for write in (1, 2):
            for torn in (0, 1, 27, 511, 512):
                with self.subTest(write=write, torn=torn), sim.SlotStore() as store:
                    store.install(2)
                    self.assertEqual(self.boot(store, cut=write, torn=torn), 'cut')
                    trials = 0
                    while self.boot(store)[0] == 1:
                        trials += 1
                    self.assertLessEqual(trials, 2)
                    self.assertGreaterEqual(trials, 1)
                    self.assertEqual(self.boot(store), (0, None))


def compile_loader(directory):
    """Also used by the QEMU update test, which needs the same boot choice."""
    (directory / 'shim.h').write_text(SHIM)
    for name in HEADERS:
        (directory / name).parent.mkdir(exist_ok=True)
        (directory / name).write_text('#include "shim.h"\n')
    (directory / 'main.c').write_text(MAIN)
    loader, boot = ROOT / 'board/nokia-beatles/normal-loader', ROOT / 'native/boot'
    exe = directory / 'loader'
    subprocess.run(['cc', '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter',
                    '-I', directory, '-I', loader, '-I', boot, directory / 'main.c',
                    loader / 'openflip-slot.c', boot / 'slot.c', boot / 'sha256.c', '-o', exe], check=True)
    return exe


if __name__ == '__main__':
    unittest.main()
