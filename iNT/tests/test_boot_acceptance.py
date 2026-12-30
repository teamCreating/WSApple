# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for iNT/tests/boot_acceptance.py (A2/D2/G1-G3)."""
import json
from pathlib import Path
import tempfile
import unittest

from boot_acceptance import (
    BOOT_MODES,
    REQUIRED_APPS,
    aggregate_acceptance,
    load_run_record,
    main,
    parse_latency_markers,
    render_markdown,
)


def _write_run(
    root: Path,
    name: str,
    *,
    boot_mode: str = "manual",
    divisor: int = 1,
    exit_code: int = 0,
    exit_category: str = "window-close",
    clean_exit: bool = True,
    paint_ms: float | None = 12000.0,
    input_ms: float | None = 13000.0,
    response_ms: float | None = 13500.0,
    gpu_zero_upload: bool = True,
    round_trip_verified: bool = True,
    panel_verified: bool = True,
    window_verified: bool = True,
    stderr_lines: list[str] | None = None,
    root_hash: str = "a" * 64,
    ipa_queue: dict | None = None,
) -> Path:
    folder = root / name
    folder.mkdir(parents=True)
    frame = dict(pid=19, version=30, token=8, surface=5, sequence=8)
    report = {
        "bootMode": boot_mode,
        "bootClockDivisor": divisor,
        "bootProcessLimit": 192,
        "network": "off",
        "runtimeExitCode": exit_code,
        "exitClassification": {"category": exit_category, "clean": clean_exit, "exitCode": exit_code, "source": "boot-shutdown"},
        "hostSha256": "b" * 64,
        "bridgeSha256": "c" * 64,
        "preparedHomePrefs": False,
        "preparedSkipSetup": boot_mode == "skip-setup",
        "disabledJobs": {},
        "panelOutput": {**frame, "verified": panel_verified, "nonUniformRGB": panel_verified},
        "windowPaint": {**frame, "verified": window_verified},
        "settingsRoundTrip": {"roundTripVerified": round_trip_verified, "launched": round_trip_verified},
        "timing": {
            "clockSource": "monotonic_ns",
            "prepMs": 100.0,
            "guestRunMs": 15000.0,
            "verifyMs": 50.0,
            "totalMs": 15150.0,
            "firstWindowPaintMs": paint_ms,
            "firstInputMs": input_ms,
            "firstGuestResponseMs": response_ms,
            "operable": False,
        },
    }
    if ipa_queue is not None:
        report["ipaQueue"] = ipa_queue
    (folder / "phase5a.json").write_text(json.dumps(report), encoding="utf-8")
    (folder / "regression.json").write_text(json.dumps({"rootHash": root_hash, "withinBudget": True}), encoding="utf-8")
    if stderr_lines is None:
        stderr_lines = [f"boot-clock divisor={divisor}", "boot-window-start tick=1000"]
        if gpu_zero_upload:
            stderr_lines.extend([
                "system-gpu adapter=NVIDIA GeForce RTX 3050 Laptop GPU luid=1260a scanout=1",
                "system-panel pid=19 version=30 token=8 surface=5 size=1170x2532 sequence=8",
                "system-gpu painted pid=19 sequence=8 surface=5 luid=1260a backend=d3d12 upload=0",
                "window-scanout pid=19 version=30 token=8 surface=5 sequence=8 tick=13000",
                "system-paint pid=19 version=30 token=8 surface=5 size=1170x2532 sequence=8",
            ])
        if input_ms is not None:
            stderr_lines.append("window-hid contact phase=1 interval-ms=0 lag-ms=2")
    (folder / "startup.stderr.log").write_text("\n".join(stderr_lines) + "\n", encoding="utf-8")
    return folder


class BootAcceptanceTests(unittest.TestCase):
    def test_gpu_probe_only_is_not_operable(self):
        lines = [
            "boot-clock divisor=1",
            "boot-window-start tick=1000",
            "boot-gpu-probe clear=1 elapsed_ms=16",
            "system-gpu adapter=NVIDIA GeForce RTX 3050 Laptop GPU luid=1260a scanout=1",
        ]
        parsed = parse_latency_markers(lines)
        self.assertTrue(parsed["gpuProbeOnly"])
        self.assertFalse(parsed["realWindowPaint"])
        self.assertFalse(parsed["gpuZeroUpload"])
        self.assertFalse(parsed["operable"])
        self.assertIn("gpu-probe-only", parsed["nonOperableReasons"])

    def test_static_welcome_without_input_is_not_operable(self):
        lines = [
            "boot-clock divisor=1",
            "boot-window-start tick=1000",
            "system-gpu adapter=NVIDIA GeForce RTX 3050 Laptop GPU luid=1260a scanout=1",
            "system-panel pid=19 version=30 token=8 surface=5 size=1170x2532 sequence=8",
            "system-gpu painted pid=19 sequence=8 surface=5 luid=1260a backend=d3d12 upload=0",
            "window-scanout pid=19 version=30 token=8 surface=5 sequence=8 tick=5000",
            "system-paint pid=19 version=30 token=8 surface=5 size=1170x2532 sequence=8",
        ]
        parsed = parse_latency_markers(lines, first_boot_readiness={"screenState": "welcome"})
        self.assertTrue(parsed["gpuZeroUpload"])
        self.assertTrue(parsed["staticWelcomeOnly"])
        self.assertFalse(parsed["operable"])
        self.assertIn("static-welcome-only", parsed["nonOperableReasons"])

    def test_queued_input_without_guest_response_is_not_operable(self):
        lines = [
            "boot-clock divisor=1",
            "boot-window-start tick=1000",
            "system-gpu adapter=NVIDIA GeForce RTX 3050 Laptop GPU luid=1260a scanout=1",
            "system-panel pid=19 version=30 token=8 surface=5 size=1170x2532 sequence=8",
            "system-gpu painted pid=19 sequence=8 surface=5 luid=1260a backend=d3d12 upload=0",
            "window-scanout pid=19 version=30 token=8 surface=5 sequence=8 tick=5000",
            "window-hid contact phase=1 interval-ms=0 lag-ms=3",
        ]
        parsed = parse_latency_markers(lines)
        self.assertTrue(parsed["inputObserved"])
        self.assertTrue(parsed["queuedInputOnly"])
        self.assertFalse(parsed["guestResponseObserved"])
        self.assertFalse(parsed["operable"])
        self.assertIn("queued-input-without-guest-response", parsed["nonOperableReasons"])

    def test_interactive_response_marks_operable(self):
        lines = [
            "boot-clock divisor=1",
            "boot-window-start tick=1000",
            "system-gpu adapter=NVIDIA GeForce RTX 3050 Laptop GPU luid=1260a scanout=1",
            "system-panel pid=19 version=30 token=8 surface=5 size=1170x2532 sequence=8",
            "system-gpu painted pid=19 sequence=8 surface=5 luid=1260a backend=d3d12 upload=0",
            "window-scanout pid=19 version=30 token=8 surface=5 sequence=8 tick=5000",
            "window-hid contact phase=1 interval-ms=0 lag-ms=3",
            "window-scanout pid=19 version=30 token=9 surface=5 sequence=9 tick=5100",
        ]
        animated = parse_latency_markers(lines, require_zero_upload=True)
        self.assertFalse(animated["operable"])
        self.assertTrue(animated["queuedInputOnly"])
        self.assertEqual(animated["afterInputScanoutSequence"], 9)
        parsed = parse_latency_markers(lines, require_zero_upload=True,
                                       first_boot_readiness={"setupLifecycle": {"postSwipeReactivated": True}})
        self.assertTrue(parsed["operable"])
        self.assertTrue(parsed["gpuZeroUpload"])
        self.assertEqual(parsed["firstWindowPaintTickMs"], 4000.0)
        self.assertEqual(parsed["afterInputScanoutSequence"], 9)
        self.assertEqual(parsed["nonOperableReasons"], [])

    def test_three_repeat_worst_case_aggregation(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            records = []
            for mode in BOOT_MODES:
                for idx, paint in enumerate((10000.0, 25000.0, 18000.0), start=1):
                    folder = _write_run(root, f"{mode}-{idx}", boot_mode=mode, paint_ms=paint,
                                        input_ms=paint + 100, response_ms=paint + 500)
                    records.append(load_run_record(folder))
            summary = aggregate_acceptance(records, commit="deadbeef", expected_repeats=3)
            self.assertTrue(summary["overallAccepted"])
            for mode in BOOT_MODES:
                entry = summary["bootModes"][mode]
                self.assertEqual(entry["runCount"], 3)
                self.assertEqual(entry["worstCaseTimings"]["firstWindowPaintMs"]["max"], 25000.0)
                self.assertTrue(entry["passed"])

    def test_response_budget_requires_ordered_request_relative_times(self):
        with tempfile.TemporaryDirectory() as tmp:
            for idx, (paint, contact, response) in enumerate((
                (100, 200, 180000), (100, 200, None), (100, None, 300),
                (None, 200, 300), (100, 200, 199), (201, 200, 300),
            )):
                folder = _write_run(Path(tmp), str(idx), paint_ms=paint, input_ms=contact, response_ms=response)
                record = load_run_record(folder)
                self.assertTrue(record["singleRunGraphicsPass"])
                self.assertFalse(record["responseWithinBudget"])
                self.assertFalse(record["singleRunPass"])

    def test_metrics_cannot_certify_a_boot_even_with_matching_frames(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = _write_run(Path(tmp), "sparse")
            path = folder / "phase5a.json"
            report = json.loads(path.read_text())
            for mode in ("metrics", "unrecognized"):
                path.write_text(json.dumps(report | {"evidenceMode": mode}))
                record = load_run_record(folder)
                self.assertFalse(record["operable"])
                self.assertFalse(record["singleRunGraphicsPass"])
                self.assertFalse(record["singleRunPass"])
                self.assertIn("diagnostic-evidence", record["nonOperableReasons"])

    def test_backend_and_full_boot_evidence_must_match(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = _write_run(Path(tmp), "gpu")
            self.assertEqual(load_run_record(folder)["gpuBackend"], "d3d12")
            log = folder / "startup.stderr.log"
            raw = log.read_text()
            log.write_text(raw.replace("backend=d3d12", "backend=dcomp"))
            self.assertEqual(load_run_record(folder)["gpuBackend"], "dcomp")
            log.write_text(raw.replace("divisor=1", "divisor=4"))
            self.assertFalse(load_run_record(folder)["singleRunPass"])
            log.write_text(raw)
            path = folder / "phase5a.json"
            report = json.loads(path.read_text())
            for change in ({"disableMissingJobs": True}, {"disabledJobs": {"x": True}}, {"preparedHomePrefs": True},
                           {"serviceProfile": "idroid"}):
                path.write_text(json.dumps(report | change))
                self.assertFalse(load_run_record(folder)["singleRunPass"])
            report["windowPaint"]["version"] += 1
            path.write_text(json.dumps(report))
            record = load_run_record(folder)
            self.assertFalse(record["gpuZeroUpload"])
            self.assertIsNone(record["gpuBackend"])
            self.assertFalse(record["singleRunPass"])

    def test_lsd_progress_is_per_verified_attempt(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = _write_run(Path(tmp), "stores")
            path = folder / "phase5a.json"
            report = json.loads(path.read_text())
            attempts = [
                dict(pid=1, imageVerified=False, cacheRenameLines={"main": 12}),
                dict(pid=110, imageVerified=True, cacheRenameLines={"systemDataOnly": 24293},
                     bundleScans={"Applications": {"distinctInfoPlists": 76},
                                  "System/Library/ExtensionKit/Extensions": {"distinctInfoPlists": 179}}),
            ]
            report["services"] = {"com.apple.lsd": {"attempts": attempts}}
            path.write_text(json.dumps(report))
            first = load_run_record(folder)["launchServices"]
            self.assertEqual(first["appOpens"], 76)
            self.assertFalse(first["storeRenamed"])
            self.assertEqual(first["attempts"][0]["systemDataOnlyRenameLine"], 24293)
            attempts.append(dict(pid=111, imageVerified=True, cacheRenameLines={"main": 89}))
            path.write_text(json.dumps(report))
            record = load_run_record(folder)
            self.assertIsNone(record["launchServices"]["storeRenamed"])
            self.assertEqual(len(record["launchServices"]["attempts"]), 2)
            md = render_markdown(aggregate_acceptance([record]))
            self.assertIn("| 110 | 76 | 179 | 24293 | — |", md)
            self.assertIn("| 111 | 0 | 0 | — | 89 |", md)

    def test_rejects_mixing_clock_divisors(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            r1 = load_run_record(_write_run(root, "norm", divisor=1))
            r4 = load_run_record(_write_run(root, "scaled", divisor=4))
            with self.assertRaises(ValueError) as ctx:
                aggregate_acceptance([r1, r4])
            self.assertIn("clock divisors", str(ctx.exception))

            scaled_only = aggregate_acceptance([r4], expected_repeats=1)
            self.assertFalse(scaled_only["normalClockAcceptanceEligible"])
            self.assertFalse(scaled_only["overallAccepted"])

    def test_rejects_cross_run_cherry_picking(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            # Run A: fast zero-upload paint, clean exit, NO input/operability.
            run_a = load_run_record(_write_run(
                root, "fast-no-input",
                boot_mode="manual",
                paint_ms=5000.0,
                input_ms=None,
                response_ms=None,
                round_trip_verified=False,
            ))
            # Run B: operable & clean exit, NO window paint (timeout/late).
            run_b = load_run_record(_write_run(
                root, "late-operable",
                boot_mode="manual",
                exit_code=125,
                exit_category="budget-timeout",
                clean_exit=False,
                paint_ms=None,
                gpu_zero_upload=False,
                panel_verified=False,
                window_verified=False,
                stderr_lines=["boot-clock divisor=1", "boot-window-start tick=1000", "window-hid contact phase=1 interval-ms=0 lag-ms=2"],
            ))
            self.assertFalse(run_a["singleRunPass"])
            self.assertFalse(run_b["singleRunPass"])
            summary = aggregate_acceptance([run_a, run_b], expected_repeats=2)
            self.assertFalse(summary["overallAccepted"])
            self.assertFalse(summary["bootModes"]["manual"]["passed"])
            self.assertEqual(summary["bootModes"]["manual"]["singleRunPassCount"], 0)

    def test_f3_clean_vs_pending_ipa_separation(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            clean = load_run_record(
                _write_run(root, "clean", paint_ms=11000.0),
                pending_ipa_state="clean-cold-boot",
            )
            pending = load_run_record(
                _write_run(root, "pending", paint_ms=42000.0),
                pending_ipa_state="with-pending-ipa",
            )
            summary = aggregate_acceptance([clean, pending], expected_repeats=1)
            self.assertEqual(summary["coldBootComparison"]["cleanColdBoot"]["worstCaseTimings"]["firstWindowPaintMs"]["max"], 11000.0)
            self.assertEqual(summary["coldBootComparison"]["withPendingIpa"]["worstCaseTimings"]["firstWindowPaintMs"]["max"], 42000.0)
            md = render_markdown(summary)
            self.assertIn("Clean cold boot", md)
            self.assertIn("With pending IPA", md)

    def test_f3_auto_separates_from_phase5a_ipa_queue(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            clean_dir = _write_run(
                root,
                "clean-auto",
                boot_mode="reuse-data",
                paint_ms=10500.0,
                ipa_queue={
                    "present": False,
                    "envId": None,
                    "pendingInstallCount": 0,
                    "pendingUninstallCount": 0,
                    "hasPendingIpa": False,
                },
            )
            pending_dir = _write_run(
                root,
                "pending-auto",
                boot_mode="reuse-data",
                paint_ms=39000.0,
                ipa_queue={
                    "present": True,
                    "envId": "env-test-1",
                    "pendingInstallCount": 1,
                    "pendingUninstallCount": 0,
                    "hasPendingIpa": True,
                },
            )
            count_only_dir = _write_run(
                root,
                "pending-count-only",
                boot_mode="reuse-data",
                paint_ms=45000.0,
                ipa_queue={
                    "present": True,
                    "envId": "env-test-2",
                    "pendingInstallCount": 2,
                    "pendingUninstallCount": 0,
                },
            )
            legacy_dir = _write_run(root, "legacy-no-queue", boot_mode="reuse-data", paint_ms=20000.0)

            out_json = root / "acc.json"
            out_md = root / "acc.md"
            rc = main([
                "--run", str(clean_dir),
                "--run", str(pending_dir),
                "--run", str(count_only_dir),
                "--run", str(legacy_dir),
                "--expected-repeats", "1",
                "--output-json", str(out_json),
                "--output-md", str(out_md),
            ])
            self.assertEqual(rc, 1)
            data = json.loads(out_json.read_text(encoding="utf-8"))
            cb = data["coldBootComparison"]
            self.assertEqual(cb["cleanColdBoot"]["runIds"], ["clean-auto"])
            self.assertEqual(cb["cleanColdBoot"]["worstCaseTimings"]["firstWindowPaintMs"]["max"], 10500.0)
            self.assertEqual(cb["cleanColdBoot"]["pendingInstallTotal"], 0)
            self.assertEqual(cb["withPendingIpa"]["runIds"], ["pending-auto", "pending-count-only"])
            self.assertEqual(cb["withPendingIpa"]["worstCaseTimings"]["firstWindowPaintMs"]["max"], 45000.0)
            self.assertEqual(cb["withPendingIpa"]["pendingInstallTotal"], 3)
            self.assertEqual(cb["unknown"]["runIds"], ["legacy-no-queue"])
            md = out_md.read_text(encoding="utf-8")
            self.assertIn("Pending installs", md)
            self.assertIn("`clean-cold-boot`", md)
            self.assertIn("`with-pending-ipa`", md)

            # Explicit override continues to take precedence over phase5a.json.
            override = load_run_record(pending_dir, pending_ipa_state="clean-cold-boot")
            self.assertEqual(override["pendingIpaState"], "clean-cold-boot")
            self.assertTrue(override["ipaQueue"]["hasPendingIpa"])

    def test_eight_app_matrix_and_no_cherry_pick(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            r1 = load_run_record(
                _write_run(root, "r1", boot_mode="manual"),
                app_statuses={"Preferences": "pass", "MobilePhone": "partial", "交路查询": "pass"},
            )
            r2 = load_run_record(
                _write_run(root, "r2", boot_mode="manual"),
                app_statuses={"Preferences": "fail", "MobilePhone": "pass", "交路查询": "pending"},
            )
            summary = aggregate_acceptance([r1, r2], expected_repeats=2)
            self.assertEqual(set(summary["appsMatrix"].keys()), set(REQUIRED_APPS))
            self.assertEqual(summary["appsMatrix"]["Preferences"]["overall"], "fail")
            self.assertEqual(summary["appsMatrix"]["MobilePhone"]["overall"], "partial")
            self.assertEqual(summary["appsMatrix"]["交路查询"]["overall"], "pending")
            md = render_markdown(summary)
            for app in REQUIRED_APPS:
                self.assertIn(app, md)

    def test_cli_writes_json_and_markdown(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            run_dir = _write_run(root, "one", boot_mode="manual", divisor=1)
            out_json = root / "out.json"
            out_md = root / "out.md"
            rc = main(["--run", str(run_dir), "--expected-repeats", "1", "--output-json", str(out_json), "--output-md", str(out_md)])
            # Only 1 of 3 boot modes is present, so overall acceptance is False (exit 1).
            self.assertEqual(rc, 1)
            data = json.loads(out_json.read_text(encoding="utf-8"))
            self.assertEqual(data["clockDivisor"], 1)
            self.assertIn("# Phase 5A Boot Acceptance Matrix", out_md.read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
