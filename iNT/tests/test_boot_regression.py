import contextlib
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from boot_24c69 import BASELINES, FILES, main, record, service_options

from boot_regression import scanout


class ScanoutTests(unittest.TestCase):
    def test_pinned_replay(self):
        for profile, (root, runtime, identity, host, required) in BASELINES.items():
            with self.subTest(profile=profile), tempfile.TemporaryDirectory() as tmp, \
                    contextlib.redirect_stderr(io.StringIO()), patch("boot_24c69.subprocess.run") as run, \
                    patch("boot_24c69.digest") as digest, patch("boot_24c69.root_hash") as scan, \
                    patch("boot_24c69.record", return_value=0) as record_result:
                evidence = Path(tmp) / "run"
                argv = ["boot", str(evidence), "--baseline", profile]
                with patch("sys.argv", argv + ["--candidate", tmp]), self.assertRaises(SystemExit):
                    main()
                with patch("sys.argv", argv):
                    digest.return_value = bytes(32)
                    with self.assertRaises(SystemExit):
                        main()
                    scan.assert_not_called()
                    files = FILES | {"iuwp.exe": host}
                    digest.side_effect = lambda p: bytes.fromhex(files[p.relative_to(runtime).as_posix()])
                    scan.return_value = "changed"
                    with self.assertRaises(SystemExit):
                        main()
                    run.assert_not_called()
                    scan.return_value = identity
                    run.side_effect = lambda *a, **kw: evidence.mkdir() or run.return_value
                    self.assertEqual(main(), 0)
                    self.assertIn(root, run.call_args.args[0])
                    self.assertEqual(tuple(record_result.call_args.kwargs["required"]), required)
                    self.assertFalse(record_result.call_args.args[2])

    def test_expanded_services_retain_firmware_job_policy(self):
        for expanded, limit in ((False, "64"), (True, "128")):
            options = service_options(expanded)
            self.assertEqual(options[options.index("--boot-process-limit") + 1], limit)
            self.assertIn("--track-installed-daemons", options)
            self.assertEqual("--disable-missing-jobs" in options, not expanded)

    def test_pinned_boot_does_not_relocate_data(self):
        with patch("sys.argv", ["boot", "run", "--fresh-data-dir", "volume"]), contextlib.redirect_stderr(io.StringIO()) as err:
            with self.assertRaises(SystemExit):
                main()
        self.assertIn("--fresh-data-dir requires --expanded-services", err.getvalue())

    def test_expanded_process_budget(self):
        for limit in (144, 160, 176, 192, 224):
            self.assertEqual(service_options(True, limit),
                             ["--boot-process-limit", str(limit), "--track-installed-daemons"])
        for limit, flags in ((144, []), (127, ["--expanded-services"]), (225, ["--expanded-services"])):
            argv = ["boot", "run", "--expanded-process-limit", str(limit), *flags]
            with patch("sys.argv", argv), contextlib.redirect_stderr(io.StringIO()) as err, self.assertRaises(SystemExit):
                main()
            self.assertIn("--expanded-process-limit", err.getvalue())

    def test_policy_fileports_require_matched_bridge(self):
        from boot_24c69 import POLICY_IPC
        self.check_candidate_bridge("--policy-fileports", POLICY_IPC)

    def test_indexed_notifications_require_matched_bridge(self):
        from boot_24c69 import INDEXED_IPC
        self.check_candidate_bridge("--indexed-notifications", INDEXED_IPC)

    def test_short_scans_require_matched_bridge(self):
        from boot_24c69 import SHORT_SCAN_IPC
        self.check_candidate_bridge("--short-scans", SHORT_SCAN_IPC)

    def test_handoff_wake_requires_matched_bridge(self):
        from boot_24c69 import HANDOFF_IPC
        self.check_candidate_bridge("--handoff-wake", HANDOFF_IPC)

    def test_compact_staging_requires_matched_bridge(self):
        from boot_24c69 import STAGING_IPC
        self.check_candidate_bridge("--compact-staging", STAGING_IPC)

    def test_send_watch_requires_matched_bridge(self):
        from boot_24c69 import SEND_WATCH_IPC
        self.check_candidate_bridge("--send-watch", SEND_WATCH_IPC)

    def test_ipc_wake_fix_requires_matched_bridge(self):
        from boot_24c69 import IPC_WAKE_FIX
        self.check_candidate_bridge("--ipc-wake-fix", IPC_WAKE_FIX)

    def test_boot_attach_fix_requires_matched_bridge(self):
        from boot_24c69 import BOOT_ATTACH_FIX
        self.check_candidate_bridge("--boot-attach-fix", BOOT_ATTACH_FIX)

    def test_slim_bridge_fix_requires_matched_bridge(self):
        from boot_24c69 import SLIM_BRIDGE_FIX
        self.check_candidate_bridge("--slim-bridge-fix", SLIM_BRIDGE_FIX)

    def test_serve_prio_fix_requires_matched_bridge(self):
        from boot_24c69 import SERVE_PRIO_FIX
        self.check_candidate_bridge("--serve-prio-fix", SERVE_PRIO_FIX)

    def test_symptomsd_requires_matched_bridge(self):
        from boot_24c69 import SYMPTOMSD_IPC
        self.check_candidate_bridge("--symptomsd-role", SYMPTOMSD_IPC)

    def test_sender_hints_require_matched_bridge(self):
        from boot_24c69 import SENDER_HINT_IPC
        self.check_candidate_bridge("--sender-hints", SENDER_HINT_IPC)

    def test_transfer_routes_require_matched_bridge(self):
        from boot_24c69 import TRANSFER_IPC
        self.check_candidate_bridge("--transfer-routes", TRANSFER_IPC)

    def test_rpc_routes_require_matched_bridge(self):
        from boot_24c69 import ROUTED_IPC
        self.check_candidate_bridge("--rpc-routes", ROUTED_IPC)

    def test_send_possible_requires_matched_bridge(self):
        from boot_24c69 import SEND_POSSIBLE_IPC
        self.check_candidate_bridge("--send-possible", SEND_POSSIBLE_IPC)

    def check_candidate_bridge(self, option, ipc):
        with tempfile.TemporaryDirectory() as tmp, contextlib.redirect_stderr(io.StringIO()), \
                patch("boot_24c69.subprocess.run") as run, patch("boot_24c69.digest") as digest, \
                patch("boot_24c69.root_hash", return_value="candidate"), \
                patch("boot_24c69.record", return_value=0):
            runtime = Path(tmp).resolve()
            evidence = runtime / "run"
            argv = ["boot", str(evidence), "--candidate", tmp, "--candidate-runtime", tmp, option]
            with patch("sys.argv", argv), self.assertRaises(SystemExit):
                main()
            argv.append("--expanded-services")
            files = FILES | ipc
            digest.side_effect = lambda p: bytes.fromhex(files[p.relative_to(runtime).as_posix()])
            for name in ipc:
                files[name] = "00" * 32
                with patch("sys.argv", argv), self.assertRaises(SystemExit):
                    main()
                files[name] = ipc[name]
            run.assert_not_called()
            run.side_effect = lambda *a, **kw: evidence.mkdir() or run.return_value
            with patch("sys.argv", argv):
                self.assertEqual(main(), 0)
            self.assertNotIn("--disable-missing-jobs", run.call_args.args[0])
            self.assertEqual(run.call_args.kwargs["env"].get("IUWP_BOOT_ROUTE_ID"),
                             "5b9175" if option in ("--handoff-wake", "--compact-staging", "--rpc-routes",
                                                        "--send-watch", "--transfer-routes", "--sender-hints",
                                                        "--symptomsd-role", "--ipc-wake-fix",
                                                        "--boot-attach-fix", "--slim-bridge-fix",
                                                        "--serve-prio-fix") else None)
            self.assertEqual(run.call_args.kwargs["env"].get("IUWP_BOOT_ROUTE_FILE"),
                             str(evidence / "boot-routes.log") if option in ("--send-watch", "--transfer-routes",
                                                                             "--sender-hints", "--symptomsd-role",
                                                                             "--ipc-wake-fix", "--boot-attach-fix",
                                                                             "--slim-bridge-fix",
                                                                             "--serve-prio-fix") else None)

    def test_window_paint_does_not_prove_daemon_exec(self):
        for verified in (False, True):
            with tempfile.TemporaryDirectory() as tmp, contextlib.redirect_stdout(None), \
                    patch("boot_24c69.check", return_value=dict(runtimeExitCode=0, withinBudget=True)):
                folder = Path(tmp)
                report = {"services": {"powerd": {"imageVerified": True}, "battery": {"imageVerified": verified}}}
                (folder / "phase5a.json").write_text(json.dumps(report))
                self.assertEqual(record(folder, "test", True, 0, required=["powerd", "battery"]), int(not verified))
                self.assertEqual(record(folder, "test", True, 0, required=["absent"]), 1)

    def test_restarted_daemon_cannot_hide_crash(self):
        with tempfile.TemporaryDirectory() as tmp, contextlib.redirect_stdout(None), \
                patch("boot_24c69.check", return_value=dict(runtimeExitCode=0, withinBudget=True)):
            folder = Path(tmp)
            crash = dict(signal="SIGTRAP", line=45)
            attempts = [dict(pid=32, imageVerified=True, crashSignal=crash), dict(pid=50, imageVerified=True)]
            services = {"audio": dict(imageVerified=True, attempts=attempts)}
            (folder / "phase5a.json").write_text(json.dumps(dict(services=services)))
            self.assertEqual(record(folder, "test", True, 0, required=["audio"]), 1)
            report = json.loads((folder / "regression.json").read_text())
            self.assertTrue(report["requiredImages"]["audio"])
            self.assertEqual(report["requiredCrashes"], [dict(label="audio", pid=32, **crash)])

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
