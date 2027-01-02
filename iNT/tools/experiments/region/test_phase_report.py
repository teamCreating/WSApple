# SPDX-License-Identifier: GPL-3.0-only
"""Synthetic marker tests for overlap, input windows and log validation."""
from collections import Counter
from pathlib import Path
import tempfile
import unittest

from phase_report import Marker, intervals, parse, summarize
from profile_runs import orders


def trace():
    frame = ["compose", "layout", "sample", "paint", "painted", "submit"]
    tags = ["loaded", *frame] + ["submitted", "input", "input", *frame] * 3
    points = Counter()
    marks = []
    for n, phase in enumerate(tags, 1):
        points["SwiftUICore" if phase == "input" else "UIKitCore"] += 1
        marks.append(Marker(phase, n * 1000000, n * 700000, n * 100000, n, n, points.copy()))
    return marks


class PhaseReport(unittest.TestCase):
    case = {"action": ["tap"], "reset": ["tap"]}

    def test_disjoint_costs(self):
        groups = dict(intervals(self.case, trace()))
        cold = groups["through_first"]
        self.assertEqual(float(cold["wall_ms"]), 16)
        self.assertEqual(float(cold["translate_ms"]), 1.6)
        self.assertEqual(float(cold["compose_ex_jit_ms"]), 9)
        self.assertEqual(float(cold["engine_elsewhere_ms"]), 3.6)
        self.assertEqual(float(cold["other_elsewhere_ms"]), 1.8)
        self.assertEqual(float(cold["paint_ms"]), 2)

    def test_reset_excluded(self):
        marks = trace()
        for mark in marks[16:]:
            mark.ns += 100000000
            mark.samples["SwiftUI"] += 100
        groups = dict(intervals(self.case, marks))
        self.assertEqual(groups["first"], groups["repeat"])
        self.assertEqual(groups["repeat"]["SwiftUI"], 0)
        self.assertEqual(groups["repeat"]["SwiftUICore"], 1)
        self.assertEqual(groups["repeat"]["graph_in_compose"], 0)
        self.assertEqual(groups["repeat"]["graph_before_compose"], 1)
        self.assertEqual(float(groups["repeat"]["input_to_compose_ms"]), 2)
        self.assertEqual(groups["launch"]["input_samples"], 0)

    def test_samples_follow_intervals(self):
        text = ("iNTPhaseSample AttributeGraph 4\niNTPhase input 11 7 2 1 1\niUWPFrame 0 input\n"
                "iNTPhaseSample SwiftUI 6\niNTPhase compose 25 20 5 4 9\niUWPFrame 1 compose\n")
        markers, state, font = parse(text)
        self.assertEqual((state, font), (0, 0))
        self.assertEqual(markers[1].samples - markers[0].samples, Counter(SwiftUI=6))
        for invalid in (text.replace("1 compose", "1 paint"), text.replace("25 20", "25 3"),
                        text.replace("25 20", "25 22"), text.replace("25 20", "25 8"),
                        text.replace("SwiftUI 6", "SwiftUI -1"), text + "Unexpected error\n"):
            with self.assertRaises(ValueError):
                parse(invalid)

    def test_guest_clock_control(self):
        text = "".join(f"iUWPFrame {m.ns // 1000} {m.phase}\n" for m in trace())
        marks, _, _ = parse(text, markers_only=True)
        self.assertEqual(dict(intervals(self.case, marks, markers_only=True)),
                         {"first": "7.000", "repeat": "7.000"})
        detail = dict(intervals(self.case, marks, markers_only=True, guest_detail=True))
        self.assertEqual(detail["first_input_to_compose"], "2.000")
        self.assertEqual(detail["repeat_compose"], "5.000")
        for invalid in (text.replace("2000 compose", "20 compose", 1),
                        "iNTPhaseSample SwiftUI 3\n" + text, "iNTPhase loaded 1 1 0 0 0\n" + text):
            with self.assertRaises(ValueError):
                parse(invalid, markers_only=True)

    def test_balanced_schedules(self):
        combined = orders(False) + orders(True)
        self.assertEqual(len(set(combined)), 6)
        for mode in (False, True):
            for position in zip(*orders(mode)):
                self.assertCountEqual(position, "URW")
            schedule = orders(mode, True)
            for position in zip(*schedule):
                self.assertCountEqual(position, "URWB")
            self.assertEqual(len({(a, b) for row in schedule for a, b in zip(row, row[1:])}), 12)

    def test_memory_control(self):
        rows = orders(True, memory_pair=True)
        for position in zip(*rows):
            self.assertCountEqual(position, "MMRR")
        for markers, baseline in [(False, False), (True, True)]:
            with self.assertRaises(ValueError):
                orders(markers, baseline, memory_pair=True)

    def test_guest_series(self):
        case = dict(self.case, name="fixture", rgb="expected")
        markers = "".join(f"iUWPFrame {m.ns // 1000} {m.phase}\n" for m in trace())
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            manifest = root / "runs.csv"
            for baseline, pair in ((False, False), (True, False), (False, True)):
                lines = ["case,round,position,host,elapsed_ns,submits,rgb_sha256\n"]
                for group, seq in enumerate(orders(True, baseline, pair), 1):
                    for pos, key in enumerate(seq, 1):
                        lines.append(f"fixture,{group},{pos},{key},40000000,4,expected\n")
                        (root / f"0-{group}-{key}.log").write_text(markers, encoding="utf-8")
                manifest.write_text("".join(lines), encoding="utf-8")
                rows = list(summarize(root, [case], True, baseline, pair))
                self.assertEqual(len(rows), len(lines) - 1)
                self.assertEqual(rows[0]["repeat_ms"], "7.000")
                if baseline or pair:
                    self.assertEqual(rows[0]["loaded_through_first_ms"], "15.000")
                    self.assertEqual(rows[0]["first_compose_ms"], "5.000")
                else:
                    self.assertNotIn("loaded_through_first_ms", rows[0])
                for broken in (lines[:-1], lines + lines[1:2]):
                    manifest.write_text("".join(broken), encoding="utf-8")
                    with self.assertRaises(ValueError):
                        list(summarize(root, [case], True, baseline, pair))

    def test_incomplete_or_overlapping(self):
        marks = trace()
        with self.assertRaises(ValueError):
            list(intervals(self.case, marks[:-1]))
        marks[-1].translate = marks[-1].ns * 2
        with self.assertRaises(ValueError):
            list(intervals(self.case, marks))


if __name__ == "__main__":
    unittest.main()
