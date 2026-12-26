"""Check Metal presentation and audio evidence with recorded trace formats."""
import unittest

from PIL import Image

from ios_metal_audio import capture_steps, delivered_in_order, inspect_run, tap_timings


class MetalAudioEvidence(unittest.TestCase):
    def setUp(self):
        self.frame = Image.new("RGB", (2, 1))
        self.frame.putpixel((1, 0), (255, 0, 0))
        self.trace = (b"capture Metal drawable=9 size=2x1 capture_us=42\n"
                      b"iUWPAudio stopped callbacks=10 submitted=256 nonzero=32 error=0\n"
                      b"audio WASAPI submitted=256 position=240 clock_status=0\n")

    def test_queue_backpressure_preserves_required_waits(self):
        report = dict(taps=[dict(drawable=31, poll_us=10)], captured_drawable=45)
        requested = [("31", ".48,.49")]
        self.assertTrue(delivered_in_order(report, requested, 43))
        self.assertFalse(delivered_in_order(report, requested, 45))
        del report["taps"][0]["poll_us"]
        self.assertFalse(delivered_in_order(report, requested, 43))

    def test_absolute_tap_frames(self):
        self.assertEqual(capture_steps(8, []), ["--wait-frames", "8"])
        self.assertEqual(capture_steps(8, [("1", "0,1"), ("3", ".5,.4"), ("4", "1,1")]),
                         ["--tap", "0,1", "--wait-frames", "1", "--tap", ".5,.4",
                          "--tap", "1,1", "--wait-frames", "4"])
        self.assertEqual(capture_steps(1, [("1", "0,0")]), ["--tap", "0,0"])
        for taps in [[("2", "0,0"), ("2", "0,0")], [("9", "0,0")], [("1", "nan,1")]]:
            with self.assertRaises(ValueError):
                capture_steps(8, taps)

    def test_tap_observations_require_delivery(self):
        rows = tap_timings(
            b"capture tap=1 drawable=5 enqueue_us=1000\n"
            b"capture Metal drawable=6 size=2x1 capture_us=1500\n"
            b"pc=1 capture tap=1 poll_us=2000\n"
            b"capture tap=1 audio_write_us=2500 rate=48000\n"
            b"capture Metal drawable=7 size=2x1 capture_us=3000\n"
            b"capture tap=2 drawable=7 enqueue_us=3100\n"
            b"capture tap=2 audio_write_us=3500 rate=48000\n")
        self.assertEqual(rows[0]["poll_ms"], 1)
        self.assertEqual(rows[0]["next_capture_ms"], 2)
        self.assertEqual(rows[0]["next_audio_write_ms"], 1.5)
        self.assertEqual(rows[1], dict(tap=2, drawable=7, enqueue_us=3100))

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
