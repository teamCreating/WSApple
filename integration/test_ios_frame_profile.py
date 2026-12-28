"""Synthetic counters cover interval accounting without a GPU or firmware."""
import unittest

from ios_frame_profile import analyze, render_html
from ios_gpu_engines import summarize


class EngineProfile(unittest.TestCase):
    def test_overlapping_engines_and_variable_intervals(self):
        stats = summarize([(0, None, {"a": 0, "b": 0}), (1, None, {"a": 10_000_000, "b": 8_000_000}),
                           (4, None, {"a": 15_000_000, "b": 1})])
        self.assertEqual(stats["a"]["busy_ms"], 1500)
        self.assertEqual(stats["a"]["busy_pct"], 37.5)
        self.assertEqual(stats["a"]["peak_pct"], 100)
        self.assertEqual(stats["b"]["busy_pct"], 80)
        self.assertEqual(stats["b"]["intervals"], 1)

    def test_missing_or_invalid_intervals(self):
        for samples in ([], [(0, None, {}), (1, None, {"a": 0})],
                        [(0, None, {"a": 1}), (0, None, {"a": 2})]):
            with self.assertRaises(ValueError):
                summarize(samples)


class FrameProfile(unittest.TestCase):
    def setUp(self):
        self.lines = """iNTFrame 1 1000000 500000 0 0 0 0 0 0 1280 720
iNTFramePC 2 100000 outside-cache
iNTMetal 2 12 2 3000000 2000000 88
iNTMetal 2 0 1 1000000 1000000 0
iNTLongTrap 2 -47 mach_msg2_trap 4300000
iNTFrame 2 21000000 16500000 1000000 5000000 3000000 2000000 10 12 1280 720
iNTPaint 2 22500000 500000 d3d12
iNTPaint 2 23500000 700000 d3d12
iNTFramePC 3 144000 Some Library
iNTFrame 3 71000000 66500000 2000000 6000000 3000000 2000000 13 14 1280 720
""".splitlines()

    def test_queued_gpu_finishes_after_frame(self):
        lines = self.lines[:5] + ["iNTGpuBegin 22", "iNTQueued 2 22", "iNTWake 2 0 0 0 0",
                                 self.lines[5], "iNTGpuTime combined 5000000", "iNTGpuEnd 22",
                                 "iNTGpuTime copy 800000", "iNTWake 3 0 0 0 0"] + self.lines[6:]
        _, rows = analyze(lines)
        self.assertEqual(rows[0]["gpu_ms"], 5)
        self.assertEqual(rows[1]["gpu_ms"], .8)

    def test_direct_render_after_paint(self):
        lines = self.lines[:5] + ["iNTGpuBegin 23", "iNTQueued 2 23", "iNTGpuSignal 23 direct",
                                 *self.lines[5:7], "iNTGpuTime direct 4200000", "iNTGpuEnd 23",
                                 *self.lines[7:]]
        _, rows = analyze(lines)
        self.assertEqual(rows[0]["gpu_direct_ms"], 4.2)
        self.assertEqual(rows[0]["gpu_ms"], 4.2)
        self.assertIsNone(rows[1]["gpu_direct_ms"])

    def test_split_and_join(self):
        report, rows = analyze(self.lines)
        r = rows[0]
        self.assertEqual([r[k+"_ms"] for k in ("interval", "execution", "translation", "metal",
                                               "other_trap", "scheduler", "wait", "outside")],
                         [20, 10, 1, 4, 1, 1, 2, 1])
        self.assertEqual((r["paint_ms"], r["submit_to_paint_ms"]), (.5, 1.5))
        self.assertIsNone(rows[1]["paint_ms"])
        self.assertEqual(report["commands"]["DrawResident"]["longest_ms"], 2)
        self.assertEqual(report["commands"]["Scanout"]["calls"], 1)
        self.assertEqual(report["long_traps_ms"], {"mach_msg2_trap[-47]": 4.3})
        self.assertEqual(r["longest_trap_ms"], 4.3)
        self.assertEqual(report["paints"], {"d3d12": 1, "unobserved": 1})

    def test_worker_deltas_require_consecutive_markers(self):
        self.lines[0:0] = ["iNTWorker 1 30000 0 0", "iNTWorker 2 73000 23100 4"]
        _, (a, b) = analyze(self.lines)
        self.assertEqual((a["worker_cycles"], a["worker_log_ms"], a["processor"]), (43000, .0231, 4))
        self.assertIsNone(b["worker_cycles"])
        self.assertIsNone(b["worker_log_ms"])

    def test_wakes_and_synchronous_gpu_spans(self):
        self.lines[1:1] = ["iNTGpuTime render 500000", "iNTGpuTime render 200000",
                           "iNTGpuTime copy 100000", "iNTWake 2 3 1900000 300000 200000"]
        self.lines[-1:-1] = ["iNTGpuTime combined 600000", "iNTWake 3 0 0 0 0"]
        _, (a, b) = analyze(self.lines)
        self.assertAlmostEqual(a["requested_ms"] + a["late_ms"] - a["early_ms"], a["wait_ms"])
        self.assertEqual((a["wakes"], a["gpu_ms"], a["gpu_render_ms"], a["gpu_copy_ms"]), (3, .8, .7, .1))
        self.assertEqual(b["gpu_combined_ms"], .6)
        self.assertIsNone(b["gpu_render_ms"])
        self.assertIsNone(a["gpu_combined_ms"])

    def test_html_escapes_guest_strings(self):
        report, rows = analyze(self.lines)
        rows[0]["top_image"] = "</script><script>"
        page = render_html(report, rows)
        self.assertNotIn("PROFILE_DATA", page)
        self.assertNotIn("</script><script>", page)
        self.assertIn(r"\u003c/script>", page)

    def test_range_and_threshold(self):
        report, _ = analyze(self.lines, first=3, threshold=45)
        self.assertEqual(report["slow_count"], 1)
        self.assertEqual(report["slow_cpu"]["images"], [("Some Library", 1)])
        self.assertEqual(report["commands"], {})
        self.assertEqual(report["metrics"]["interval_ms"]["p95"], 50)
        with self.assertRaises(ValueError):
            analyze(self.lines, threshold=float("nan"))

    def test_missing_and_invalid_records(self):
        with self.assertRaises(ValueError):
            analyze([self.lines[0], self.lines[-1]])
        with self.assertRaises(RuntimeError):
            analyze(self.lines * 2)
        with self.assertRaises(ValueError):
            analyze(self.lines + ["iNTFrame 4 1 1 1 1 1 1 1 1 1 1"])
