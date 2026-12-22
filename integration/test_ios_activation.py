"""Exercise Phase 5B report calculations without booting a guest."""

import unittest

from ios_windows import activation_metrics


class ActivationMetrics(unittest.TestCase):
    def test_inclusive_limits_and_nearest_rank(self):
        samples = [800, 500] + [400] * 13 + [300] * 15
        report = activation_metrics(samples)
        self.assertEqual(report["p50_ms"], 300)
        self.assertEqual(report["p95_ms"], 500)
        self.assertTrue(all(target["met"] for target in report["targets"].values()))
        self.assertEqual(samples[0], 800)

    def test_independent_limits(self):
        for samples, expected in (([301] * 30, (False, True)),
                                  ([200] * 28 + [501, 600], (True, False)),
                                  ([501], (False, False))):
            with self.subTest(expected=expected):
                targets = activation_metrics(samples)["targets"]
                self.assertEqual((targets["p50_ms"]["met"], targets["p95_ms"]["met"]), expected)

    def test_empty_sample_rejected(self):
        with self.assertRaises(ValueError):
            activation_metrics([])
