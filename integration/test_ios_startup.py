import unittest

from ios_startup import check_boot, first_submit, compare


class StartupTests(unittest.TestCase):
    def test_first_submit_only(self):
        row = first_submit([b"iNTCpuPhase compose 100 80 30 10 10 0 3 0",
                            b"iNTCpuPhase submitted 2000000 1800000 1000000 40 60 10 123 0",
                            b"iNTCpuPhase submitted 4000000 2000000 20 40 60 10 999 0"])
        self.assertEqual((row["guest_ms"], row["translation_ms"], row["blocks"]), (2, 1, 123))

    def test_dispatch_is_diagnostic_only(self):
        line = b"iNTCpuPhase submitted 2100000 1800000 1000000 100000 60 10 123 0"
        profile = line + b" " + b" ".join(str(n).encode() for n in range(15))
        row = first_submit([profile], dispatch=True)
        self.assertEqual(row["execution_ms"], 0.7)
        self.assertEqual(row["dispatch"]["ret"], {"fast": 9, "fallback": 10, "exit": 11})
        self.assertEqual(row["dispatch"]["misses"], 13)
        with self.assertRaises(ValueError):
            first_submit([line], dispatch=True)
        with self.assertRaises(ValueError):
            first_submit([profile])
        with self.assertRaises(ValueError):
            first_submit([b"iNTCpuPhase submitted 12 10 7 4 2 0 1 0"])

    def test_missing_or_invalid_sample(self):
        for lines in ([], [b"iUWPFrame 100 submitted"], [b"iNTCpuPhase submitted 2 1 3 0 0 0 1 0"]):
            with self.assertRaises(ValueError):
                first_submit(lines)

    def test_bounded_checkpoint_needs_both_verified_images(self):
        report = dict(exitClassification=dict(category="budget-timeout", clean=False),
                      timedOut=False, runtimeExitCode=125, targetImagesVerified=True, launchdVerified=True)
        targets = {"a", "b"}
        observations = {"a": 5, "b": 3}
        self.assertEqual(check_boot(report, observations, targets)["images_ms"], 5)
        with self.assertRaises(RuntimeError):
            check_boot(report, {"a": 5}, targets)
        for key in ("targetImagesVerified", "launchdVerified", "timedOut"):
            with self.assertRaises(RuntimeError):
                check_boot({**report, key: not report[key]}, observations, targets)
        report["exitClassification"]["category"] = "guest-abort"
        with self.assertRaises(RuntimeError):
            check_boot(report, observations, targets)

    def test_comparison_rejects_incomplete_or_mismatched_inputs(self):
        base = dict(complete=True, inputs={"build": "same"}, medians={"verify": {"verify_ms": 100}})
        other = {**base, "medians": {"verify": {"verify_ms": 125}}}
        self.assertEqual(compare(base, other), {"verify": 25})
        for change in (dict(complete=False), dict(inputs={}), dict(medians={})):
            with self.assertRaises(ValueError):
                compare(base, {**other, **change})
