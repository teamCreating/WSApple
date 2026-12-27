"""Exercise Phase 5B report calculations without booting a guest."""

from contextlib import redirect_stderr, redirect_stdout
import io
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import MagicMock, Mock, patch

from PIL import Image

from ios_evidence import experiment_metadata
from ios_windows import (activation_metrics, activation_trace_times, parse_options,
                         query_train, startup_times, window_size_restore_time, write_activation_report)


class ExperimentEvidence(unittest.TestCase):
    args = ["--tool", "tool.exe", "--host", "host.exe", "--sysroot", "firmware", "--routing", "routing.ipa"]

    def test_first_paint_clocks(self):
        entry = b"iUWP startup-qpc=150,2000\n"
        paint = b"iUWP first-paint-qpc=270\n"
        self.assertEqual(startup_times(entry + paint, 100), (60, 85))
        self.assertEqual(startup_times(entry + paint), (60, None))
        for trace in (entry, paint, entry + paint * 2, entry + paint.replace(b"270", b"100"),
                      entry.replace(b"2000", b"0") + paint):
            with self.subTest(trace=trace), self.assertRaises(ValueError):
                startup_times(trace)
        with self.assertRaises(ValueError):
            startup_times(entry + paint, 151)

    def test_saved_evidence_requires_guest_model(self):
        for extra in ([], ["--guest-model", "  "]):
            with self.subTest(extra=extra), redirect_stderr(io.StringIO()) as errors:
                with self.assertRaises(SystemExit):
                    parse_options([*self.args, "--evidence", "evidence", *extra])
                self.assertIn("--evidence requires an explicit --guest-model", errors.getvalue())
        self.assertIsNone(parse_options(self.args).evidence)
        options = parse_options([*self.args, "--evidence", "evidence", "--guest-model", "  Test Guest  "])
        self.assertEqual(options.guest_model, "Test Guest")

    def test_activation_report_reuses_metadata_and_actual_bundle_identifier(self):
        firmware = {"version": "1.2", "build": "3E4", "device_class": None}
        host_model = {"model": "Test Host", "build": "12345"}
        with patch("ios_evidence.subprocess.check_output", return_value=json.dumps(host_model)) as query:
            experiment = experiment_metadata(firmware, "Test Guest")
            self.assertEqual(experiment["guest_os"], {"version": "1.2", "build": "3E4"})
            self.assertEqual(experiment["guest_model_label"], "Test Guest")
            self.assertEqual(experiment["host"], host_model)
            with TemporaryDirectory() as tmp, redirect_stdout(io.StringIO()):
                directory = Path(tmp)
                options = SimpleNamespace(evidence=directory, tool=directory / "wsapple.exe",
                                          host=directory / "iuwp.exe")
                ipa = directory / "fixture.ipa"
                for path in (options.tool, options.tool.with_name("wsapple-window.exe"), options.host, ipa):
                    path.write_bytes(b"fixture")
                write_activation_report(options, experiment, "test.example.fixture",
                                        [(1, 2, 3, 4, 1, 2, .2, .3, .4, .5, .6, .8, 2.5, []),
                                         (1, 2, 3, 4, 1, 2, .2, .3, .4, .5, .6, .8, None, [])], ipa)
                report = json.loads((directory / "activation-performance.json").read_text(encoding="utf-8"))
            query.assert_called_once()
        self.assertEqual({key: report[key] for key in experiment}, experiment)
        self.assertEqual(report["application"], "test.example.fixture")
        self.assertEqual(report["native_activation_entry_ms"], [.8, .8])
        self.assertEqual(report["workspace_lookup_end_ms"], [.4, .4])
        self.assertEqual(report["window_size_restored_entry_ms"], [2.5, None])


class RoutingQueryEvidence(unittest.TestCase):
    def test_records_the_checked_frame_on_success_or_timeout(self):
        for timed_out in (False, True):
            with self.subTest(timed_out=timed_out), TemporaryDirectory() as tmp:
                trace = Path(tmp) / "guest.log"
                trace.write_bytes(b"trustd reply test verdict=4\n")
                shortcut = MagicMock()
                app = shortcut.open.return_value.__enter__.return_value
                app.trace.name = trace
                checked_frame = Image.new("L", (400, 200), color=255 if timed_out else 0)
                timeout = TimeoutError("results")

                def wait(ready, *_args, **_kwargs):
                    self.assertEqual(ready(), not timed_out)
                    if timed_out:
                        raise timeout

                app.wait.side_effect = wait
                record = Mock()
                with patch("ios_windows.frame", return_value=checked_frame) as capture:
                    if timed_out:
                        with self.assertRaises(TimeoutError) as caught:
                            query_train(shortcut, "G2", record)
                        self.assertIs(caught.exception, timeout)
                        self.assertEqual(timeout.__notes__, ["Guest TLS trust replies during this launch: 1"])
                        record.assert_called_once_with("routing-online-timeout", checked_frame)
                    else:
                        with redirect_stdout(io.StringIO()):
                            query_train(shortcut, "G2", record)
                        record.assert_called_once_with("routing-online", checked_frame)
                capture.assert_called_once_with(app)


class ActivationTraceTimes(unittest.TestCase):
    def test_old_host(self):
        self.assertEqual(activation_trace_times(b"iUWP window reused\n", 100, 2000), [None] * 8)
        legacy = b"iUWP restore-qpc=120,123\n"
        self.assertEqual(activation_trace_times(legacy, 100, 2000), [10, 11.5] + [None] * 6)

    def test_shell_relative_times(self):
        trace = (b"iUWP window reused\r\niUWP activation-qpc=119\r\niUWP restore-qpc=120,123\r\n"
                 b"WSApple activation-qpc=101,107,110,113,125\n")
        self.assertEqual(activation_trace_times(trace, 100, 2000), [10, 11.5, .5, 3.5, 5, 6.5, 12.5, 9.5])

    def test_invalid_records(self):
        for pair in (b"99,102", b"110,109", b"100,", b"100,101\niUWP restore-qpc=102,103"):
            with self.subTest(pair=pair), self.assertRaises(ValueError):
                activation_trace_times(b"iUWP restore-qpc=" + pair, 100, 2000)

    def test_invalid_process_order(self):
        for trace in (b"WSApple activation-qpc=101,102,103,104,102",
                      b"WSApple activation-qpc=101,102,103,104,109\niUWP activation-qpc=103",
                      b"iUWP activation-qpc=125\niUWP restore-qpc=120,123"):
            with self.subTest(trace=trace), self.assertRaises(ValueError):
                activation_trace_times(trace, 100, 2000)


    def test_window_size_trace_uses_first_marker_at_or_after_request(self):
        trace = io.BytesIO(b"iUWP window-size-restored-qpc=119\r\n"
                           b"frame submitted\r\n"
                           b"iUWP window-size-restored-qpc=120\r\n"
                           b"iUWP window-size-restored-qpc=150\r\n")
        self.assertEqual(window_size_restore_time(trace, 120, 100, 2000), 10)

    def test_window_size_trace_missing_marker_or_request(self):
        marker = b"iUWP window-size-restored-qpc=123"
        self.assertIsNone(window_size_restore_time(io.BytesIO(marker + b"\n"), None, 100, 2000))
        self.assertIsNone(window_size_restore_time(io.BytesIO(marker + b"\n"), 124, 100, 2000))
        self.assertIsNone(window_size_restore_time(io.BytesIO(marker), 120, 100, 2000))
        self.assertIsNone(window_size_restore_time(io.BytesIO(b"frame submitted\n"), 120, 100, 2000))


class ActivationMetrics(unittest.TestCase):
    def test_inclusive_limits_and_nearest_rank(self):
        samples = [800, 500] + [400] * 13 + [300] * 15
        report = activation_metrics(samples)
        self.assertEqual(report["p50_ms"], 300)
        self.assertEqual(report["p95_ms"], 500)
        self.assertTrue(all(target["met"] for target in report["targets"].values()))
        self.assertEqual(samples[0], 800)

    def test_independent_limits(self):
        for samples, expected in (([301] * 30, (False, True)),
                                  ([200] * 28 + [501, 600], (True, False)),
                                  ([501], (False, False))):
            with self.subTest(expected=expected):
                targets = activation_metrics(samples)["targets"]
                self.assertEqual((targets["p50_ms"]["met"], targets["p95_ms"]["met"]), expected)

    def test_empty_sample_rejected(self):
        with self.assertRaises(ValueError):
            activation_metrics([])
