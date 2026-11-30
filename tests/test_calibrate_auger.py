"""Unit tests for auger calibration math (no Arduino or pyserial needed)."""
import sys
import types
import unittest

# calibrate_auger imports cat_servo_bridge, which imports pyserial lazily;
# stub it anyway so the test never depends on hardware packages.
sys.modules.setdefault("serial", types.ModuleType("serial"))

from calibrate_auger import parse_kv, portion_ms, summarize  # noqa: E402


class SummaryTests(unittest.TestCase):
    def test_grams_per_second_and_per_rev(self):
        rows = [
            {"grams": 4.0, "actual_ms": 1000},
            {"grams": 4.4, "actual_ms": 1000},
            {"grams": 8.4, "actual_ms": 2000},
        ]
        s = summarize(rows, ms_per_rev=1000)
        self.assertAlmostEqual(s["grams_per_second"], 4.2, places=6)
        self.assertAlmostEqual(s["grams_per_rev"], 4.2, places=6)
        self.assertEqual(s["trials"], 3)

    def test_single_trial_has_zero_stdev(self):
        s = summarize([{"grams": 5, "actual_ms": 2500}])
        self.assertEqual(s["grams_stdev"], 0.0)
        self.assertAlmostEqual(s["grams_per_second"], 2.0)
        self.assertNotIn("grams_per_rev", s)

    def test_empty_rows_rejected(self):
        with self.assertRaises(ValueError):
            summarize([])

    def test_portion_ms(self):
        self.assertEqual(portion_ms(20.0, 4.0), 5000)
        with self.assertRaises(ValueError):
            portion_ms(20.0, 0)

    def test_parse_kv(self):
        self.assertEqual(parse_kv("RUN_DONE ms=1203 reason=TIME"),
                         {"ms": "1203", "reason": "TIME"})


if __name__ == "__main__":
    unittest.main()
