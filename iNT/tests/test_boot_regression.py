import contextlib
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from boot_24c69 import record, service_options

from boot_regression import scanout


class ScanoutTests(unittest.TestCase):
    def test_expanded_services_retain_firmware_job_policy(self):
        for expanded, limit in ((False, "64"), (True, "104")):
            options = service_options(expanded)
            self.assertEqual(options[options.index("--boot-process-limit") + 1], limit)
            self.assertIn("--track-installed-daemons", options)
            self.assertEqual("--disable-missing-jobs" in options, not expanded)

    def test_window_paint_does_not_prove_daemon_exec(self):
        for verified in (False, True):
            with tempfile.TemporaryDirectory() as tmp, contextlib.redirect_stdout(None), \
                    patch("boot_24c69.check", return_value=dict(runtimeExitCode=0, withinBudget=True)):
                folder = Path(tmp)
                report = {"services": {"powerd": {"imageVerified": True}, "battery": {"imageVerified": verified}}}
                (folder / "phase5a.json").write_text(json.dumps(report))
                self.assertEqual(record(folder, "test", True, 0, required=["powerd", "battery"]), int(not verified))
                self.assertEqual(record(folder, "test", True, 0, required=["absent"]), 1)

    def test_host_replacement_invalidates_capture(self):
        observed = dict(hostSha256="different", runtimeExitCode=0, withinBudget=True)
        with tempfile.TemporaryDirectory() as tmp, contextlib.redirect_stdout(None), \
                patch("boot_24c69.check", return_value=observed):
            folder = Path(tmp)
            self.assertEqual(record(folder, "test", True, 0, tested_host="expected"), 1)
            result = json.loads((folder / "regression.json").read_text())
            self.assertFalse(result["withinBudget"])
            self.assertTrue(result["candidate"])
            self.assertEqual(result["testedHostSha256"], "expected")

    def test_no_frame_records_failure(self):
        with tempfile.TemporaryDirectory() as tmp, contextlib.redirect_stdout(None):
            folder = Path(tmp)
            (folder / "phase5a.json").write_text(json.dumps({"services": {"powerd": {"imageVerified": True}}}))
            (folder / "startup.stderr.log").write_text("")
            self.assertEqual(record(folder, "example", True, 1, required=["powerd", "battery"]), 1)
            report = json.loads((folder / "regression.json").read_text())
            self.assertEqual(report["requiredImages"], {"powerd": True, "battery": False})
            self.assertFalse(report["withinBudget"])
            self.assertEqual(report["collectorExit"], 1)
            self.assertIn("No timed panel", report["error"])

    trace = """boot-window-start tick=1000
system-gpu adapter=NVIDIA GeForce RTX 3050 Laptop GPU luid=1260a scanout=1
system-panel pid=17 version=31 token=2 surface=5 size=1170x2532 sequence=2
system-gpu painted pid=17 sequence=2 surface=5 luid=1260a backend=dcomp upload=0
window-scanout pid=17 version=31 token=2 surface=5 sequence=2 tick=172641"""

    def test_time(self):
        result = scanout(self.trace.splitlines())
        self.assertEqual(result["elapsedMs"], 171641)
        self.assertTrue(result["withinBudget"])

    def test_deadline(self):
        for tick in ("999", "181000", "181001"):
            self.assertFalse(scanout(self.trace.replace("172641", tick).splitlines())["withinBudget"])

    def test_unrelated_frame_or_cpu_fallback(self):
        for original in ("boot-window-start", "RTX 3050", "scanout=1", "system-panel",
                         "luid=1260a", "upload=0", "sequence=2", "token=2", "surface=5"):
            with self.subTest(original=original), self.assertRaises(ValueError):
                scanout(self.trace.replace(original, "missing", 1).splitlines())


if __name__ == "__main__":
    unittest.main()
