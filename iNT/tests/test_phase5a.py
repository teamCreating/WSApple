# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline tests for the Phase 5A evidence collector. No firmware or runtime needed."""
from contextlib import redirect_stderr, redirect_stdout
from io import StringIO
import json
from pathlib import Path
import plistlib
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import phase5a


UUID = "ed03d231-c47d-3f71-bec8-d9a7d8a6e2bc"
SPRING = phase5a.TARGETS["com.apple.SpringBoard"]
BACK = phase5a.TARGETS["com.apple.backboardd"]
STARTUP = f"""pc=100abc getpid[20] -> 1
com.apple.xpc.launchd| <Notice>: hello, launchd UUID: {UUID.upper()}
pc=23a posix_spawn[244] 0 path={SPRING} spawn-attr=256 task=100 pid=15 host-pid=1000 suspended=0 -> 0
pc=23a posix_spawn[244] 0 path={phase5a.PROXY} spawn-attr=256 task=100 pid=45 host-pid=1001 suspended=0 -> 0
com.apple.xpc.launchd| (user/501/com.apple.backboardd [45]) <Notice>: xpcproxy spawned with pid 45
com.apple.xpc.launchd| (user/501/com.apple.SpringBoard [15]) <Notice>: service spawned with pid 15
com.apple.xpc.launchd| (user/501/com.apple.SpringBoard [15]) <Notice>: service state: running
pc=23a posix_spawn[244] 0 path=/usr/libexec/xpcproxy child-table-full=39/39 -> errno 23
com.apple.xpc.launchd| (system/com.apple.notifyd) <Error>: Could not spawn process: 35
"""


def image(pid, path, version):
    return (f"system-image pid={pid} parent=1 uid=501 gid=501 version={version} platform=1 path={path}\n"
            f"pc=1000474f0 proc_info[336] f {pid:x} 0 0 1ede0e600 170 dyld-images-registered -> 0\n")


PROXY_IMAGE = image(45, phase5a.PROXY, 46)
BACK_IMAGE = image(45, BACK, 57)
SPRING_IMAGE = image(15, SPRING, 16)


class BootEvidence(unittest.TestCase):
    def setUp(self):
        self.folder = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()
        self.evidence = self.folder / "evidence"
        self.root = self.folder / "firmware"
        self.host = self.folder / "iuwp.exe"
        self.host.write_bytes(b"offline host")
        self.root.mkdir()
        self.args = [str(self.root), "--host", str(self.host), "--evidence-dir", str(self.evidence)]
        self.enterContext(redirect_stdout(StringIO()))
        self.enterContext(redirect_stderr(StringIO()))

    def test_proxies_and_pending_waits(self):
        workers = self.folder / "workers"
        workers.mkdir()
        (self.folder / "startup.stderr.log").write_bytes(b"guest\x0c\xff\rdata\n" + STARTUP.encode())
        (workers / "45.stderr.log").write_text(PROXY_IMAGE + f"pc=ab execve[59] path={BACK} -> 0\n",
                                              encoding="utf-8")
        (workers / "15.stderr.log").write_text(SPRING_IMAGE +
            "pc=cd boot-lookup=com.apple.system.notification_center pid=15 -> waiting thread=1\n"
            " ipc=recv resumed thread=1 -> 0\n"
            "pc=cd ipc=send port=1f03 id=3ff size=24 kr=0 -> waiting thread=1\n"
            "pc=cd setgid[181] 1f5 -> errno 4e\n", encoding="utf-8")
        report = phase5a.inspect_boot(self.folder, [UUID])
        self.assertFalse(report["targetImagesVerified"])
        services = report["services"]
        back = services["com.apple.backboardd"]["attempts"][0]
        self.assertTrue(back["proxyVerified"])
        self.assertFalse(back["imageVerified"])
        spring = services["com.apple.SpringBoard"]["attempts"][0]
        self.assertTrue(spring["imageVerified"])
        self.assertEqual(spring["spawnLine"], 4)
        self.assertEqual(spring["images"][0]["dyldLine"], 2)
        self.assertIn("notification_center", spring["recentLookups"][-1]["text"])
        self.assertIn("id=3ff", spring["pendingWaits"]["1"]["text"])
        self.assertEqual(spring["recentErrors"][0]["line"], 6)
        self.assertEqual(report["spawnDiagnostics"]["childTableFull"], {"39/39": 1})
        self.assertIn("35", services["com.apple.notifyd"]["launchdErrors"][0]["text"])

    def test_rejects_unrelated_worker_or_dyld_event(self):
        worker = self.folder / "45.stderr.log"
        for trace in (BACK_IMAGE, PROXY_IMAGE.replace("platform=1", "platform=0") + BACK_IMAGE):
            with self.subTest(trace=trace):
                worker.write_text(trace, encoding="utf-8")
                self.assertFalse(phase5a.inspect_worker(worker, 45, BACK, True)["imageVerified"])
        for trace in (
            BACK_IMAGE.replace("pid=45", "pid=46"),
            BACK_IMAGE.replace("parent=1", "parent=2"),
            BACK_IMAGE.replace("platform=1", "platform=0"),
            BACK_IMAGE.replace("version=57", "version=46"),
            BACK_IMAGE.replace("f 2d ", "f 45 "),
            BACK_IMAGE.replace(" -> 0", " -> errno 4e"),
            BACK_IMAGE.replace(BACK, BACK + ".other"),
            BACK_IMAGE.splitlines(keepends=True)[0] + image(45, "/other", 58),
            BACK_IMAGE.splitlines(keepends=True)[0] + "system-image malformed\n" + BACK_IMAGE.splitlines()[1],
        ):
            with self.subTest(trace=trace):
                worker.write_text(PROXY_IMAGE + trace, encoding="utf-8")
                self.assertFalse(phase5a.inspect_worker(worker, 45, BACK, True)["imageVerified"])

    def test_launchd_correlation(self):
        workers = self.folder / "workers"
        workers.mkdir()
        (workers / "15.stderr.log").write_text(SPRING_IMAGE, encoding="utf-8")
        (workers / "45.stderr.log").write_text(PROXY_IMAGE + BACK_IMAGE, encoding="utf-8")
        for startup in (
            STARTUP.replace(UUID.upper(), "unknown"),
            STARTUP.replace("getpid[20] -> 1", "getpid[20] -> 10"),
            STARTUP.replace("pid=15 host-pid", "pid=16 host-pid"),
            STARTUP.replace("spawned with pid 45", "spawned with pid 44"),
            STARTUP.replace("suspended=0 -> 0", "suspended=0 -> errno 23"),
            STARTUP.replace(phase5a.PROXY, "/other"),
        ):
            with self.subTest(startup=startup):
                (self.folder / "startup.stderr.log").write_text(startup, encoding="utf-8")
                self.assertFalse(phase5a.inspect_boot(self.folder, [UUID])["targetImagesVerified"])

    def run_collector(self, *extra, status=0, timeout=False):
        def run(command, *, env, stdout, stderr, **kwargs):
            workers = Path(env["IUWP_BOOT_TRACE_DIR"])
            self.assertEqual(workers, self.evidence / "workers")
            self.assertEqual(command[command.index("--network") + 1], "off")
            self.assertEqual(command[command.index("--system-data") + 1], self.evidence / "var")
            self.assertIn("--boot", command)
            self.assertIn("--trace", command)
            (workers / "15.stderr.log").write_text(SPRING_IMAGE, encoding="utf-8")
            (workers / "45.stderr.log").write_text(PROXY_IMAGE + BACK_IMAGE, encoding="utf-8")
            stdout.write(b"raw\xff")
            stderr.write(STARTUP.encode())
            if timeout:
                raise subprocess.TimeoutExpired(command, kwargs["timeout"])
            if status:
                stderr.write(b"iuwp: guest exceeded execution budget\n")
            return subprocess.CompletedProcess(command, status)

        with patch.object(phase5a, "executable_uuids", return_value=[UUID]), patch.object(subprocess, "run", run):
            code = phase5a.main([*self.args, *extra])
        return code, json.loads((self.evidence / "phase5a.json").read_text(encoding="utf-8"))

    def test_diagnostic_subset_only_changes_new_volume(self):
        config = self.root / "System/Library/xpc/launchd.plist"
        config.parent.mkdir(parents=True)
        (self.root / "present").touch()
        original = plistlib.dumps({"LaunchDaemons": {
            "a": {"Label": "svc.a", "Program": "/missing"},
            "b": {"Label": "svc.b", "ProgramArguments": ["/usr/libexec/absent", "extra"]},
            "c": {"Label": "present", "Program": "/present", "ProgramArguments": ["/missing"]},
            "d": {"Label": "relative", "Program": "relative"},
            "e": {"Label": "empty", "ProgramArguments": []},
            "f": {"Label": "outside", "Program": "/../outside"},
            "g": {"Label": "bad", "ProgramArguments": "/not-an-array"},
            "h": {"Program": "/no-label"},
            "i": {"Label": "ambiguous", "Program": "/present"},
            "j": {"Label": "ambiguous", "Program": "/absent"},
            "k": {"Label": "svc.a", "ProgramArguments": ["/missing"]},
        }})
        config.write_bytes(original)
        code, report = self.run_collector("--disable-missing-jobs", "--prepare-log-dirs", "--prepare-user-dirs",
                                          "--display", "390x844@3",
                                          "--timeout-ms", "15000", "--boot-process-limit", "40")
        self.assertEqual(code, 0)
        self.assertTrue(report["targetImagesVerified"])
        self.assertEqual(report["disabledJobs"], {"svc.a": "/missing", "svc.b": "/usr/libexec/absent"})
        self.assertIn("limitation", report)
        disabled = self.evidence / "var/db/com.apple.xpc.launchd/disabled.plist"
        self.assertEqual(plistlib.loads(disabled.read_bytes()), {"svc.a": True, "svc.b": True})
        self.assertEqual(config.read_bytes(), original)
        self.assertEqual(report["preparedLogDirs"], ["db/diagnostics", "db/uuidtext", "log/com.apple.xpc.launchd", "logs"])
        for directory in report["preparedLogDirs"]:
            self.assertTrue((self.evidence / "var" / directory).is_dir())
        self.assertEqual(report["preparedUserDirs"], ["root/Library", "mobile/Library/MobileContainerManager", "keybags"])
        for directory in report["preparedUserDirs"]:
            self.assertEqual(list((self.evidence / "var" / directory).iterdir()), [])
        self.assertFalse((self.root / "var").exists())
        self.assertIn("390x844@3", report["command"])
        self.assertEqual((self.evidence / "startup.stdout.log").read_bytes(), b"raw\xff")
        for key in ("serviceReadiness", "firstFrame", "interaction", "phase5A"):
            self.assertEqual(report[key], "unverified")

    def test_budget_preserves_checkpoints(self):
        code, report = self.run_collector(status=125)
        self.assertEqual(code, 1)
        self.assertEqual(report["runtimeExitCode"], 125)
        self.assertTrue(report["targetImagesVerified"])
        self.assertIn("execution budget", report["runtimeDiagnostic"]["text"])
        self.assertFalse(report["disableMissingJobs"])
        self.assertEqual(report["preparedLogDirs"], [])
        self.assertEqual(report["preparedUserDirs"], [])
        self.assertFalse((self.evidence / "var/keybags").exists())
        self.assertFalse((self.evidence / "var/db").exists())

    def test_timeout_preserves_checkpoints(self):
        code, report = self.run_collector(timeout=True)
        self.assertEqual(code, 1)
        self.assertTrue(report["timedOut"])
        self.assertIsNone(report["runtimeExitCode"])
        self.assertTrue(report["targetImagesVerified"])

    def test_requires_new_directory_outside_firmware(self):
        self.evidence.mkdir()
        with patch.object(subprocess, "run") as run:
            for folder in (self.evidence, self.root / "evidence"):
                with self.assertRaises(SystemExit):
                    phase5a.main([*self.args[:-1], str(folder)])
            run.assert_not_called()
        self.assertFalse((self.root / "evidence").exists())


if __name__ == "__main__":
    unittest.main()
