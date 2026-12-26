"""Check Metal presentation and audio evidence with recorded trace formats."""
import unittest

from PIL import Image

from ios_metal_audio import inspect_run


class MetalAudioEvidence(unittest.TestCase):
    def setUp(self):
        self.frame = Image.new("RGB", (2, 1))
        self.frame.putpixel((1, 0), (255, 0, 0))
        self.trace = (b"capture Metal drawable=9 size=2x1 capture_us=42\n"
                      b"iUWPAudio stopped callbacks=10 submitted=256 nonzero=32 error=0\n"
                      b"audio WASAPI submitted=256 position=240 clock_status=0\n")

    def test_presentations_with_and_without_residency(self):
        for flag in (b"", b" resident=0", b" resident=1"):
            with self.subTest(flag=flag):
                trace = self.trace + b"iUWPGPU present 2x1" + flag + b" status=0\n"
                report = inspect_run(trace, self.frame, 0, 9)
                self.assertEqual(report["sampled_presentations"], 1)
                self.assertEqual(report["failures"], [])

    def test_failed_present_or_mismatched_audio_cannot_pass(self):
        trace = self.trace.replace(b"submitted=256 position", b"submitted=128 position")
        trace += b"iUWPGPU present 2x1 resident=1 status=1\n"
        report = inspect_run(trace, self.frame, 0, 9)
        self.assertEqual(report["sampled_presentations"], 0)
        self.assertIn("no successful Metal presentation", report["failures"])
        self.assertIn("WASAPI submission mismatch or missing clock record", report["failures"])
