"""Exercise the public map only. All candidate measurements are synthetic."""
from pathlib import Path
import subprocess
import sys
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "scripts/check-slot-budget.py"
MIB = 1 << 20


def run_check(**changes):
    limits = dict(root=399*MIB, boot=99*MIB, bundle=500*MIB, staging_free=500*MIB,
                  system_reserve=2*MIB, cache_reserve=2*MIB)
    limits.update(changes)
    flags = [f"--{key.replace('_', '-')}-bytes={value}" for key, value in limits.items()
             if value is not None]
    return subprocess.run([sys.executable, str(SCRIPT), *flags], capture_output=True, text=True)


class TestSlotBudget(unittest.TestCase):
    def test_reference_report_is_not_a_candidate(self):
        text = subprocess.check_output([sys.executable, str(SCRIPT)], text=True)
        for word in ("400.000 MiB", "100.000 MiB", "26.000 MiB", "MEASUREMENTS_REQUIRED"):
            self.assertIn(word, text)
        self.assertNotIn("WITHIN_SUPPLIED_BUDGETS", text)

    def test_reserves_exhaust_both_regions(self):
        exact = run_check()
        self.assertEqual(exact.returncode, 0, exact.stderr)
        self.assertEqual(exact.stdout.count("spare 0 bytes"), 3)
        for key, value, expected in (("root", 399*MIB+1, "system short by 1,024 bytes"),
                                     ("boot", 99*MIB+1, "cache short by 1,024 bytes"),
                                     ("staging_free", 500*MIB-1, "staging short by 1 byte (")):
            result = run_check(**{key: value})
            self.assertEqual(result.returncode, 1)
            self.assertIn(expected, result.stdout)

    def test_missing_or_impossible_counts(self):
        for changes in (dict(bundle=None), dict(boot=0), dict(cache_reserve=-1),
                        dict(staging_free=2448*MIB)):
            self.assertEqual(run_check(**changes).returncode, 2)


if __name__ == "__main__":
    unittest.main()
