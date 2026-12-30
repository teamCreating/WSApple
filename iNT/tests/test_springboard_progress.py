"""Offline unit tests for springboard_progress.py."""
from __future__ import annotations

import json
import tempfile
import unittest
from pathlib import Path


import springboard_progress as progress
from boot_24c69 import expanded_reports


def image_line(pid: int) -> str:
    return (f"system-image pid={pid} parent=1 uid=501 gid=501 version=1 platform=1 "
            f"path={progress.SPRINGBOARD_PATH}")


def aks_line(kr: int = 0) -> str:
    return ("pc=23fd83cd0 mach_msg2_trap[-47] 17ffffdc20 200000003 5000001513 "
            f"570300000703 af900000000 570300000000 30 0 mig=2809 ndr=1 arg0=0 arg1=37 kr={kr} -> 0")


def make_run(root: Path, label: str, pids: tuple[int, ...], lookup: str | None = None,
             spawn_pid: int | None = None, misleading_reference: bool = False) -> Path:
    run = root / label
    workers = run / "workers"
    workers.mkdir(parents=True)
    for pid in pids:
        lines = [image_line(pid)]
        if lookup is not None:
            lines.append(lookup)
        (workers / f"{pid}.stderr.log").write_text("\n".join(lines) + "\n", encoding="utf-8")
    if misleading_reference:
        (workers / "900.stderr.log").write_text(
            f"open path={progress.SPRINGBOARD_PATH} -> 3\n", encoding="utf-8")
    startup = ""
    if spawn_pid is not None:
        startup = ("pc=23fd900f8 posix_spawn[244] a b c d e path=" + progress.SPRINGBOARD_PATH
                   + f" spawn-attr=256 pid={spawn_pid} host-pid=123 suspended=0 -> 0\n")
    (run / "startup.stderr.log").write_text(startup, encoding="utf-8")
    return run


class SpringBoardProgressTests(unittest.TestCase):
    def test_post_run_reports_preserve_acceptance_result(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            reference = make_run(root, "base", (18,), aks_line())
            candidate = make_run(root, "run", (27,))
            verdict = candidate / "regression.json"
            verdict.write_text('{"withinBudget":false}', encoding="utf-8")
            expanded_reports(candidate, reference)
            self.assertEqual(json.loads(verdict.read_text()), {"withinBudget": False})
            report = json.loads((candidate / "springboard-progress.json").read_text())
            self.assertEqual(report["comparison"]["first_meaningful_divergence"]["ended"], "run")
            waits = json.loads((candidate / "ipc-waits.json").read_text())
            self.assertEqual(waits["springBoard"][0]["pid"], 27)
            self.assertEqual(waits["referenceEvidence"], "base")
            missing = progress.analyze(root / "missing", candidate)
            self.assertEqual(missing["comparison"]["first_meaningful_divergence"]["status"], "unavailable")

    def test_exact_phase5a_lookup_success_and_not_found(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            good = make_run(root, "good", (14,), aks_line(0))
            bad = make_run(root, "bad", (27,), aks_line(-536870212))
            self.assertEqual(progress.collect_run(good)["aks"]["status"], "succeeded")
            failed = progress.collect_run(bad)["aks"]
            self.assertEqual(failed["status"], "failed")
            self.assertEqual(failed["not_found"], 1)

    def test_aks_method_and_bootstrap_lookup_do_not_count_as_aks(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            run = make_run(Path(temp), "non-aks", (18,),
                           "pc=23fd83cd0 mach_msg2_trap[-47] aks-method=35 mig=2865 kr=0 -> 0")
            result = progress.collect_run(run)["aks"]
            self.assertEqual(result["status"], "not_observed")
            self.assertEqual(result["lookup_count"], 0)

    def test_inexact_aks_line_is_unavailable(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            run = make_run(Path(temp), "near", (18,),
                           "pc=23fd83cd0 mach_msg2_trap[-47] 17ffffdc20 200000003 "
                           "5000001513 570300000703 af900000000 570300000000 30 0 "
                           "mig=2809 ndr=1 arg0=0 arg1=37 kr=0 -> errno d")
            result = progress.collect_run(run)["aks"]
            self.assertEqual(result["status"], "unavailable")
            self.assertEqual(result["lookup_count"], 0)
            self.assertEqual(len(result["near_matches"]), 1)

    def test_wrong_worker_reference_is_unavailable(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            run = make_run(Path(temp), "wrong", (), misleading_reference=True)
            result = progress.collect_run(run)
            self.assertEqual(result["worker_selection"]["status"], "unavailable")
            self.assertEqual(result["aks"]["status"], "unavailable")

    def test_multiple_exact_workers_select_latest_matching_spawn(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            run = make_run(Path(temp), "multi", (18, 27), spawn_pid=27)
            selection = progress.select_worker(run)
            self.assertEqual(selection["status"], "available")
            self.assertEqual(selection["selected"]["pid"], 27)
            self.assertIn("latest", selection["selection_reason"])

    def test_multiple_workers_without_spawn_evidence_are_unavailable(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            run = make_run(Path(temp), "multi", (18, 27))
            selection = progress.select_worker(run)
            self.assertEqual(selection["status"], "unavailable")
            self.assertEqual(len(selection["candidates"]), 2)

    def test_complete_worker_without_lookup_is_not_observed(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            run = make_run(Path(temp), "none", (18,))
            self.assertEqual(progress.collect_run(run)["aks"]["status"], "not_observed")


if __name__ == "__main__":
    unittest.main()
