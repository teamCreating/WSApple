"""Check root suite dispatch and failure reporting without firmware or a running guest."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class Phase5Entrypoints(unittest.TestCase):
    def invoke(self, suite, *options):
        return subprocess.run(["pwsh", "-NoProfile", "-File", ROOT / "test.ps1", "-Suite", suite, *options],
                              capture_output=True, timeout=30)

    def test_collection_preserves_failed_preflight_and_options(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "empty firmware"
            root.mkdir()
            # The collector reads launchd before opening the host executable.
            for name in ("iuwp.exe", "iuwp-arm64.exe"):
                (Path(tmp) / name).touch()
            for suite in ("Phase5A", "Phase5A-iOS"):
                with self.subTest(suite=suite):
                    output = Path(tmp) / ("run " + suite)
                    profile = ["-ServiceProfile", "iDroid"] if suite == "Phase5A-iOS" else []
                    result = self.invoke(suite, "-IosSysroot", root, "-IosBuild", tmp, "-Evidence", output,
                                         "-BootProcessLimit", "192", "-BootDisplay", "320x480", "-BootWindow",
                                         "-BootTimeoutMs", "5000", "-BootInstructionLimit", "3000000000",
                                         "-ExperimentGuestModel", "Test device", *profile)
                    self.assertEqual(result.returncode, 1)
                    report = json.loads((output / "phase5a.json").read_text(encoding="utf-8"))
                    self.assertIn("launchd", report["error"])
                    self.assertIsNone(report["runtimeExitCode"])
                    self.assertFalse(report["targetImagesVerified"])
                    self.assertEqual(report["bootProcessLimit"], 192)
                    self.assertEqual(report["serviceProfile"], "idroid" if profile else "full")
                    self.assertEqual(report["idleExitRequested"], bool(profile))
                    self.assertEqual(report["display"], "320x480")
                    self.assertEqual(report["timeoutMs"], 5000)
                    self.assertEqual(report["instructionLimit"], 3_000_000_000)
                    self.assertTrue(report["window"])
                    self.assertEqual(report["guestModelLabel"], "Test device")

    def test_live_arguments_cannot_select_offline_checks(self):
        with tempfile.TemporaryDirectory() as tmp:
            for suite in ("Phase5Infra", "Phase5A"):
                with self.subTest(suite=suite):
                    result = self.invoke(suite, "-IosSysroot", tmp)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn(b"-IosSysroot", result.stderr)
