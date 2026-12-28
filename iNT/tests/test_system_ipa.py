# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline unit tests for the Windows-to-System-Mode IPA queue manager."""

from __future__ import annotations

import hashlib
import io
import json
import os
from pathlib import Path
import plistlib
import stat
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

ROOT = Path(__file__).resolve().parents[1]
REPO_ROOT = ROOT.parent
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / "tests"))

from tools import ipa as standalone_ipa
from tools import system_ipa
import phase5a


DEAD_PID = 999_999_937


def make_arm64_macho(
    *,
    cpu: int = 0x0100000C,
    filetype: int = 2,
    encrypted: int = 0,
    groups: list[str] | None = None,
    malformed_superblob: bool = False,
) -> bytes:
    """Build a minimal synthetic ARM64 Mach-O with optional encryption/signature commands."""
    commands = bytearray()
    ncmds = 0
    if encrypted is not None:
        # LC_ENCRYPTION_INFO_64 (cmd=0x2C, size=24, cryptoff, cryptsize, cryptid, pad)
        commands.extend(struct.pack("<IIIIII", 0x2C, 24, 0, 0, encrypted, 0))
        ncmds += 1

    sig_blob = b""
    if groups is not None or malformed_superblob:
        if malformed_superblob:
            sig_blob = struct.pack(">III", 0xFADE0CC0, 9999, 1) + b"\x00" * 16
        else:
            ent_xml = plistlib.dumps(
                {"com.apple.security.application-groups": groups},
                fmt=plistlib.FMT_XML,
            )
            ent_blob = struct.pack(">II", 0xFADE7171, 8 + len(ent_xml)) + ent_xml
            header_len = 12 + 8
            sig_blob = (
                struct.pack(">III", 0xFADE0CC0, header_len + len(ent_blob), 1)
                + struct.pack(">II", 5, header_len)
                + ent_blob
            )
        # Placeholder LC_CODE_SIGNATURE (filled after computing offset).
        sig_cmd_offset = len(commands)
        commands.extend(struct.pack("<IIII", 0x1D, 16, 0, len(sig_blob)))
        ncmds += 1
    else:
        sig_cmd_offset = None

    dataoff = 32 + len(commands)
    if sig_cmd_offset is not None:
        struct.pack_into("<I", commands, sig_cmd_offset + 8, dataoff)

    header = struct.pack("<8I", 0xFEEDFACF, cpu, 0, filetype, ncmds, len(commands), 0, 0)
    return header + bytes(commands) + sig_blob + b"\x00" * 16


def build_ipa(
    destination: Path,
    *,
    bundle_id: str = "com.example.TestApp",
    executable: str = "TestApp",
    app_name: str = "TestApp.app",
    version: str = "1.0.0",
    build: str = "1",
    macho: bytes | None = None,
    extra_entries: list[tuple[str | zipfile.ZipInfo, bytes]] | None = None,
    include_plist: bool = True,
    second_app: str | None = None,
) -> Path:
    binary = macho if macho is not None else make_arm64_macho()
    info = {
        "CFBundleIdentifier": bundle_id,
        "CFBundleExecutable": executable,
        "CFBundleShortVersionString": version,
        "CFBundleVersion": build,
        "MinimumOSVersion": "17.0",
    }
    root = f"Payload/{app_name}/"
    with zipfile.ZipFile(destination, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        if include_plist:
            archive.writestr(root + "Info.plist", plistlib.dumps(info, fmt=plistlib.FMT_XML))
        archive.writestr(root + executable, binary)
        if second_app:
            archive.writestr(f"Payload/{second_app}/Info.plist", plistlib.dumps(info, fmt=plistlib.FMT_XML))
        for name, data in extra_entries or ():
            archive.writestr(name, data)
    return destination


def run_cli(*args: str) -> tuple[int, dict, str]:
    out_buf = io.StringIO()
    err_buf = io.StringIO()
    with mock.patch.object(sys, "stdout", out_buf), mock.patch.object(sys, "stderr", err_buf):
        code = system_ipa.main(list(args))
    return code, json.loads(out_buf.getvalue()), err_buf.getvalue()


class SystemIpaQueueTests(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()
        self.data_a = self.tmp / "env-a-data"
        self.data_b = self.tmp / "env-b-data"
        self.data_a.mkdir()
        self.data_b.mkdir()
        self.ipa_dir = self.tmp / "ipas"
        self.ipa_dir.mkdir()
        self.v1 = build_ipa(
            self.ipa_dir / "app-v1.ipa",
            bundle_id="com.example.Demo",
            version="1.0",
            build="10",
            macho=make_arm64_macho(groups=["group.com.example.shared"]),
            extra_entries=[
                ("Payload/TestApp.app/Helpers/worker", make_arm64_macho()),
                ("Payload/TestApp.app/PlugIns/Ext.appex/Ext", make_arm64_macho()),
            ],
        )
        self.v2 = build_ipa(
            self.ipa_dir / "app-v2.ipa",
            bundle_id="com.example.Demo",
            version="2.0",
            build="20",
            macho=make_arm64_macho(),
        )

    def test_volume_lock_path_matches_phase5a(self):
        self.assertEqual(
            system_ipa.volume_lock_path(self.data_a),
            phase5a._volume_lock_path(self.data_a),
        )

    def test_valid_ipa_preflight_and_offline_enqueue(self):
        code, res, err = run_cli(
            "--system-data", str(self.data_a),
            "--env-id", "env-alpha",
            "enqueue-install", str(self.v1),
        )
        self.assertEqual(code, 0, err)
        self.assertTrue(res["ok"])
        self.assertFalse(res["idempotent"])
        self.assertEqual(res["delivery_mode"], "offline-import")
        self.assertFalse(res["session_running"])
        self.assertIn("next System Mode boot", res["message"])

        job = res["job"]
        self.assertEqual(job["status"], "pending-install")
        self.assertEqual(job["bundle_id"], "com.example.Demo")
        self.assertEqual(job["version"], "1.0")
        self.assertEqual(job["build"], "10")
        self.assertEqual(job["package_sha256"], hashlib.sha256(self.v1.read_bytes()).hexdigest())
        self.assertFalse(job["registration_confirmed"])
        self.assertTrue(job["has_code_signature"])
        self.assertEqual(job["entitlement_group_hints"], ["group.com.example.shared"])
        self.assertIn("Helpers/worker", job["spawn_helpers"])
        self.assertNotIn("PlugIns/Ext.appex/Ext", job["spawn_helpers"])

        staged = system_ipa.queue_dir(self.data_a) / "staging" / job["staged_file"]
        self.assertTrue(staged.is_file())
        self.assertEqual(hashlib.sha256(staged.read_bytes()).hexdigest(), job["package_sha256"])

        # Offline status reports pending-install and zero installed apps until registration.
        code, status, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-alpha", "status")
        self.assertEqual(code, 0)
        self.assertEqual(status["installed_apps"], [])
        self.assertEqual(status["jobs"][0]["status"], "pending-install")

    def test_malformed_and_symlink_ipas_rejected_before_staging(self):
        # Archive containing a symlink member.
        sym_info = zipfile.ZipInfo("Payload/TestApp.app/evil-link")
        sym_info.external_attr = (stat.S_IFLNK | 0o777) << 16
        sym_ipa = build_ipa(self.ipa_dir / "symlink.ipa", extra_entries=[(sym_info, b"/etc/passwd")])

        # Traversal entry.
        trav_ipa = build_ipa(self.ipa_dir / "traversal.ipa", extra_entries=[("Payload/TestApp.app/../bad", b"x")])

        # Duplicate Windows case-insensitive path.
        dup_ipa = build_ipa(
            self.ipa_dir / "dup.ipa",
            extra_entries=[("Payload/TestApp.app/Data.txt", b"1"), ("Payload/TestApp.app/data.txt", b"2")],
        )

        # Encrypted ARM64 Mach-O.
        enc_ipa = build_ipa(self.ipa_dir / "encrypted.ipa", macho=make_arm64_macho(encrypted=1))

        # Wrong CPU architecture (x86_64).
        x64_ipa = build_ipa(self.ipa_dir / "x64.ipa", macho=make_arm64_macho(cpu=0x01000007))

        # Malformed code signature superblob.
        bad_sig_ipa = build_ipa(self.ipa_dir / "badsig.ipa", macho=make_arm64_macho(malformed_superblob=True))

        # Missing Info.plist.
        no_plist = build_ipa(self.ipa_dir / "noplist.ipa", include_plist=False)

        # Multiple .app bundles.
        two_apps = build_ipa(self.ipa_dir / "twoapps.ipa", second_app="Second.app")

        # Invalid bundle identifier.
        bad_id = build_ipa(self.ipa_dir / "badid.ipa", bundle_id="com.example/bad!")

        # Reserved Windows component name.
        reserved = build_ipa(self.ipa_dir / "reserved.ipa", extra_entries=[("Payload/TestApp.app/CON", b"x")])

        # Corrupt ZIP.
        corrupt = self.ipa_dir / "corrupt.ipa"
        corrupt.write_bytes(b"not a zip archive")

        # Invalid non-regular mode (FIFO).
        fifo_info = zipfile.ZipInfo("Payload/TestApp.app/pipe")
        fifo_info.external_attr = (stat.S_IFIFO | 0o644) << 16
        fifo_ipa = build_ipa(self.ipa_dir / "fifo.ipa", extra_entries=[(fifo_info, b"")])

        cases = [
            ("archive-symlink", sym_ipa),
            ("traversal", trav_ipa),
            ("case-duplicate", dup_ipa),
            ("encrypted", enc_ipa),
            ("wrong-arch", x64_ipa),
            ("bad-signature", bad_sig_ipa),
            ("missing-plist", no_plist),
            ("two-apps", two_apps),
            ("bad-bundle-id", bad_id),
            ("reserved-name", reserved),
            ("corrupt-zip", corrupt),
            ("fifo-entry", fifo_ipa),
        ]
        for label, bad_path in cases:
            with self.subTest(case=label):
                code, res, _ = run_cli(
                    "--system-data", str(self.data_a),
                    "enqueue-install", str(bad_path),
                )
                self.assertEqual(code, 1)
                self.assertFalse(res["ok"])
                self.assertEqual(res["stage"], "preflight")
                # Nothing should have been staged or initialized.
                self.assertFalse(system_ipa.queue_dir(self.data_a).exists())

        # Symlink / reparse point check on input IPA path itself (via checked()).
        with mock.patch.object(standalone_ipa, "checked", side_effect=ValueError("unexpected link at link.ipa")):
            code, res, _ = run_cli(
                "--system-data", str(self.data_a),
                "enqueue-install", str(self.v1),
            )
            self.assertEqual(code, 1)
            self.assertEqual(res["stage"], "preflight")
            self.assertFalse(system_ipa.queue_dir(self.data_a).exists())

    def test_cross_environment_rejection(self):
        code, res, _ = run_cli(
            "--system-data", str(self.data_a),
            "--env-id", "env-alpha",
            "enqueue-install", str(self.v1),
        )
        self.assertEqual(code, 0)
        req_id = res["job"]["request_id"]

        # Wrong --env-id rejected before staging v2.
        code, res, _ = run_cli(
            "--system-data", str(self.data_a),
            "--env-id", "env-beta",
            "enqueue-install", str(self.v2),
        )
        self.assertEqual(code, 1)
        self.assertEqual(res["stage"], "system-rejected")
        staging_files = list((system_ipa.queue_dir(self.data_a) / "staging").iterdir())
        self.assertEqual(len(staging_files), 1)

        # Wrong --env-id rejected on process-next, ack, cancel, status.
        for args in (
            ("process-next",),
            ("cancel", req_id),
            ("status",),
            ("ack", req_id, "--result", "failed", "--stage", "system-rejected"),
        ):
            code, res, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-beta", *args)
            self.assertEqual(code, 1)
            self.assertEqual(res["stage"], "system-rejected")

        # Copying env A's ipa-queue directory onto env B must be rejected via data_root binding.
        import shutil
        shutil.copytree(self.data_a / "iUWP", self.data_b / "iUWP")
        code, res, _ = run_cli(
            "--system-data", str(self.data_b),
            "--env-id", "env-alpha",
            "status",
        )
        self.assertEqual(code, 1)
        self.assertEqual(res["stage"], "system-rejected")
        self.assertIn("cross-environment", res["error"])

        # Foreign job record injected into queue.json must be rejected.
        qpath = system_ipa.queue_dir(self.data_a) / "queue.json"
        raw = json.loads(qpath.read_text(encoding="utf-8"))
        foreign_id = "f" * 24
        raw["jobs"][foreign_id] = {
            "request_id": foreign_id,
            "env_id": "env-other",
            "bundle_id": "com.other.App",
            "status": "pending-install",
        }
        qpath.write_text(json.dumps(raw), encoding="utf-8")
        code, res, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-alpha", "list")
        self.assertEqual(code, 1)
        self.assertEqual(res["stage"], "system-rejected")

    def test_hot_install_vs_offline_import_distinction(self):
        # 1. Offline when no session marker and no lock held.
        code, res, _ = run_cli(
            "--system-data", str(self.data_a),
            "--env-id", "env-hot",
            "enqueue-install", str(self.v1),
        )
        self.assertEqual(code, 0)
        self.assertEqual(res["delivery_mode"], "offline-import")
        self.assertFalse(res["session_running"])

        # 2. Stale session marker (dead PID) still reports offline-import.
        code, _, _ = run_cli(
            "--system-data", str(self.data_a),
            "--env-id", "env-hot",
            "session-start", "--pid", str(DEAD_PID),
        )
        self.assertEqual(code, 0)
        code, st, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-hot", "status")
        self.assertEqual(code, 0)
        self.assertEqual(st["session"]["delivery_mode"], "offline-import")
        self.assertTrue(st["session"]["session_marker_stale"])

        # 3. Live session marker (current PID) reports hot-install.
        code, started, _ = run_cli(
            "--system-data", str(self.data_a),
            "--env-id", "env-hot",
            "session-start", "--pid", str(os.getpid()),
        )
        self.assertEqual(code, 0)
        sess_id = started["session"]["session_id"]
        code, res2, _ = run_cli(
            "--system-data", str(self.data_a),
            "--env-id", "env-hot",
            "enqueue-install", str(self.v1),
        )
        # Idempotent retry still reports existing job; check status endpoint reports hot-install.
        self.assertEqual(code, 0)
        self.assertTrue(res2["idempotent"])
        code, st, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-hot", "status")
        self.assertEqual(st["session"]["delivery_mode"], "hot-install")
        self.assertTrue(st["session"]["session_marker_active"])

        # Stop session -> back to offline-import.
        code, _, _ = run_cli(
            "--system-data", str(self.data_a),
            "--env-id", "env-hot",
            "session-stop", "--session-id", sess_id,
        )
        self.assertEqual(code, 0)

        # 4. Held phase5a.py volume lock detects hot-install without blocking queue transactions.
        with phase5a.lock_system_data(self.data_a):
            code, res_v2, _ = run_cli(
                "--system-data", str(self.data_a),
                "--env-id", "env-hot",
                "enqueue-install",
                str(build_ipa(self.ipa_dir / "other.ipa", bundle_id="com.example.Other")),
            )
            self.assertEqual(code, 0)
            self.assertEqual(res_v2["delivery_mode"], "hot-install")
            self.assertTrue(res_v2["session_running"])
            code, st, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-hot", "status")
            self.assertTrue(st["session"]["volume_lock_held"])

    def test_explicit_registration_confirmation_and_failure_stages(self):
        code, enq, _ = run_cli(
            "--system-data", str(self.data_a),
            "--env-id", "env-reg",
            "enqueue-install", str(self.v1),
        )
        self.assertEqual(code, 0)
        req_v1 = enq["job"]["request_id"]

        code, claimed, _ = run_cli(
            "--system-data", str(self.data_a),
            "--env-id", "env-reg",
            "process-next", "--worker-pid", str(os.getpid()),
        )
        self.assertEqual(code, 0)
        self.assertEqual(claimed["job"]["status"], "installing")

        # Reject installed without --ls-registered.
        code, res, _ = run_cli(
            "--system-data", str(self.data_a), "--env-id", "env-reg",
            "ack", req_v1, "--result", "installed", "--ls-registration-id", "ls-001",
        )
        self.assertEqual(code, 1)
        self.assertEqual(res["stage"], "registration")

        # Reject installed without --ls-registration-id.
        code, res, _ = run_cli(
            "--system-data", str(self.data_a), "--env-id", "env-reg",
            "ack", req_v1, "--result", "installed", "--ls-registered",
        )
        self.assertEqual(code, 1)
        self.assertEqual(res["stage"], "registration")

        # Explicit confirmation promotes to installed.
        code, res, _ = run_cli(
            "--system-data", str(self.data_a), "--env-id", "env-reg",
            "ack", req_v1, "--result", "installed",
            "--ls-registered", "--ls-registration-id", "ls-001", "--icon-refreshed",
        )
        self.assertEqual(code, 0)
        self.assertEqual(res["job"]["status"], "installed")
        self.assertTrue(res["job"]["registration_confirmed"])
        self.assertEqual(res["installed"]["icon_slot"], "com.example.Demo")
        self.assertTrue(res["installed"]["icon_refreshed"])
        # Staged IPA & temp dir cleaned up after confirmation.
        self.assertEqual(list((system_ipa.queue_dir(self.data_a) / "staging").iterdir()), [])

        # Failed update reports exact stage and preserves existing installed v1!
        for stage in system_ipa.FAILURE_STAGES:
            with self.subTest(failure_stage=stage):
                code, enq2, _ = run_cli(
                    "--system-data", str(self.data_a), "--env-id", "env-reg",
                    "enqueue-install", str(self.v2),
                )
                self.assertEqual(code, 0)
                req_v2 = enq2["job"]["request_id"]
                code, _, _ = run_cli(
                    "--system-data", str(self.data_a), "--env-id", "env-reg",
                    "process-next", "--worker-pid", str(os.getpid()),
                )
                self.assertEqual(code, 0)
                code, failed, _ = run_cli(
                    "--system-data", str(self.data_a), "--env-id", "env-reg",
                    "ack", req_v2, "--result", "failed", "--stage", stage, "--error", f"boom-{stage}",
                )
                self.assertEqual(code, 0)
                self.assertEqual(failed["job"]["status"], "failed")
                self.assertEqual(failed["job"]["failure_stage"], stage)
                self.assertEqual(failed["job"]["error"], f"boom-{stage}")

                code, st, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-reg", "status")
                self.assertEqual(len(st["installed_apps"]), 1)
                self.assertEqual(st["installed_apps"][0]["version"], "1.0")
                self.assertEqual(st["installed_apps"][0]["icon_slot"], "com.example.Demo")

    def test_interrupted_install_recovery_and_idempotent_retry(self):
        # Place simulated guest user data on the volume.
        user_data = self.data_a / "mobile/Containers/Data/Application/demo/data.txt"
        user_data.parent.mkdir(parents=True)
        user_data.write_text("keep-me", encoding="utf-8")

        # Install v1 first.
        code, enq1, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-rec", "enqueue-install", str(self.v1))
        self.assertEqual(code, 0)
        req_v1 = enq1["job"]["request_id"]
        run_cli("--system-data", str(self.data_a), "--env-id", "env-rec", "process-next", "--worker-pid", str(os.getpid()))
        run_cli(
            "--system-data", str(self.data_a), "--env-id", "env-rec",
            "ack", req_v1, "--result", "installed", "--ls-registered", "--ls-registration-id", "ls-v1",
        )

        # Idempotent retry of already-installed v1 creates zero duplicates or extra icons.
        code, retry, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-rec", "enqueue-install", str(self.v1))
        self.assertEqual(code, 0)
        self.assertTrue(retry["idempotent"])

        # Enqueue v2, claim with a DEAD PID, drop files into temp dir, and also add an orphan temp dir.
        code, enq2, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-rec", "enqueue-install", str(self.v2))
        self.assertEqual(code, 0)
        req_v2 = enq2["job"]["request_id"]
        code, claimed2, _ = run_cli(
            "--system-data", str(self.data_a), "--env-id", "env-rec",
            "process-next", "--worker-pid", str(DEAD_PID),
        )
        self.assertEqual(code, 0)
        temp_dir = Path(claimed2["temp_path"])
        (temp_dir / "partial-extract").write_bytes(b"half")
        orphan = system_ipa.queue_dir(self.data_a) / "staging" / "tmp-orphan-dead"
        orphan.mkdir()
        (orphan / "junk").write_bytes(b"junk")

        # Recovery cleans temp payloads, keeps staged IPA, returns v2 to pending-install,
        # and leaves installed v1 + user data untouched.
        code, rec, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-rec", "recover")
        self.assertEqual(code, 0)
        self.assertFalse(temp_dir.exists())
        self.assertFalse(orphan.exists())
        self.assertEqual(user_data.read_text(encoding="utf-8"), "keep-me")
        self.assertTrue(any(item.get("request_id") == req_v2 and item.get("to_status") == "pending-install"
                            for item in rec["recovered"]))

        # Idempotent re-enqueue of v2 while pending-install returns same request_id.
        code, retry2, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-rec", "enqueue-install", str(self.v2))
        self.assertEqual(code, 0)
        self.assertTrue(retry2["idempotent"])
        self.assertEqual(retry2["job"]["request_id"], req_v2)

        # Complete v2 cleanly -> still exactly 1 installed_app entry and 1 icon_slot!
        code, claimed2b, _ = run_cli(
            "--system-data", str(self.data_a), "--env-id", "env-rec",
            "process-next", "--worker-pid", str(os.getpid()),
        )
        self.assertEqual(code, 0)
        self.assertEqual(claimed2b["job"]["request_id"], req_v2)
        code, ack2, _ = run_cli(
            "--system-data", str(self.data_a), "--env-id", "env-rec",
            "ack", req_v2, "--result", "installed", "--ls-registered", "--ls-registration-id", "ls-v2", "--icon-refreshed",
        )
        self.assertEqual(code, 0)
        code, st, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-rec", "list")
        self.assertEqual(len(st["installed_apps"]), 1)
        self.assertEqual(st["installed_apps"][0]["version"], "2.0")
        self.assertEqual(st["installed_apps"][0]["icon_slot"], "com.example.Demo")
        self.assertEqual(len(st["jobs"]), 2)
        self.assertEqual(user_data.read_text(encoding="utf-8"), "keep-me")

        # Corrupted staged payload during dead-owner recovery fails cleanly without harming installed v2.
        v3 = build_ipa(self.ipa_dir / "app-v3.ipa", bundle_id="com.example.Demo", version="3.0", build="30")
        code, enq3, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-rec", "enqueue-install", str(v3))
        req_v3 = enq3["job"]["request_id"]
        code, c3, _ = run_cli(
            "--system-data", str(self.data_a), "--env-id", "env-rec",
            "process-next", "--worker-pid", str(DEAD_PID),
        )
        Path(c3["staged_path"]).write_bytes(b"corrupted")
        code, rec3, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-rec", "recover")
        self.assertEqual(code, 0)
        self.assertTrue(any(item.get("request_id") == req_v3 and item.get("to_status") == "failed"
                            for item in rec3["recovered"]))
        code, st, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-rec", "status")
        self.assertEqual(st["installed_apps"][0]["version"], "2.0")
        self.assertEqual(user_data.read_text(encoding="utf-8"), "keep-me")

    def test_cancel_and_uninstall_state_flow(self):
        # Standalone app library records do NOT authorize System Mode uninstall.
        fake_lib = self.tmp / "standalone-apps"
        home = standalone_ipa.location(fake_lib, "com.example.Demo")
        home.mkdir(parents=True)
        (home / "current.json").write_text(
            json.dumps({"identifier": "com.example.Demo", "version": "a" * 32, "executable": "TestApp"}),
            encoding="utf-8",
        )
        run_cli("--system-data", str(self.data_a), "--env-id", "env-un", "init")
        code, res, _ = run_cli(
            "--system-data", str(self.data_a), "--env-id", "env-un",
            "enqueue-uninstall", "com.example.Demo",
        )
        self.assertEqual(code, 1)
        self.assertEqual(res["stage"], "system-rejected")

        # Cancel pending install cleans staged file.
        code, enq, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-un", "enqueue-install", str(self.v1))
        req_id = enq["job"]["request_id"]
        staged = system_ipa.queue_dir(self.data_a) / "staging" / enq["job"]["staged_file"]
        self.assertTrue(staged.is_file())
        code, cancelled, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-un", "cancel", req_id)
        self.assertEqual(code, 0)
        self.assertEqual(cancelled["job"]["status"], "cancelled")
        self.assertFalse(staged.exists())

        # Re-enqueue cancelled package reuses slot (attempt=2), install & register.
        code, enq2, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-un", "enqueue-install", str(self.v1))
        self.assertEqual(code, 0)
        self.assertEqual(enq2["job"]["request_id"], req_id)
        self.assertEqual(enq2["job"]["attempt"], 2)
        run_cli("--system-data", str(self.data_a), "--env-id", "env-un", "process-next", "--worker-pid", str(os.getpid()))
        # Cannot cancel an in-flight installing request.
        code, res, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-un", "cancel", req_id)
        self.assertEqual(code, 1)
        self.assertEqual(res["stage"], "system-rejected")
        run_cli(
            "--system-data", str(self.data_a), "--env-id", "env-un",
            "ack", req_id, "--result", "installed", "--ls-registered", "--ls-registration-id", "ls-u1",
        )

        # User data survives uninstall.
        user_file = self.data_a / "mobile/Documents/note.txt"
        user_file.parent.mkdir(parents=True)
        user_file.write_text("user-owned", encoding="utf-8")

        # Enqueue uninstall (idempotent on duplicate call).
        code, un1, _ = run_cli(
            "--system-data", str(self.data_a), "--env-id", "env-un",
            "enqueue-uninstall", "com.example.Demo",
        )
        self.assertEqual(code, 0)
        self.assertEqual(un1["job"]["status"], "pending-uninstall")
        un_req = un1["job"]["request_id"]
        code, un2, _ = run_cli(
            "--system-data", str(self.data_a), "--env-id", "env-un",
            "enqueue-uninstall", "com.example.Demo",
        )
        self.assertEqual(code, 0)
        self.assertTrue(un2["idempotent"])

        # Claim -> uninstalling -> require explicit --ls-unregistered.
        code, claimed, _ = run_cli(
            "--system-data", str(self.data_a), "--env-id", "env-un",
            "process-next", "--worker-pid", str(os.getpid()),
        )
        self.assertEqual(claimed["job"]["status"], "uninstalling")
        code, bad_ack, _ = run_cli(
            "--system-data", str(self.data_a), "--env-id", "env-un",
            "ack", un_req, "--result", "uninstalled",
        )
        self.assertEqual(code, 1)
        self.assertEqual(bad_ack["stage"], "registration")

        code, ok_ack, _ = run_cli(
            "--system-data", str(self.data_a), "--env-id", "env-un",
            "ack", un_req, "--result", "uninstalled", "--ls-unregistered", "--ls-unregistration-id", "ls-rm-1",
        )
        self.assertEqual(code, 0)
        self.assertEqual(ok_ack["job"]["status"], "uninstalled")
        self.assertTrue(ok_ack["user_data_preserved"])
        self.assertEqual(user_file.read_text(encoding="utf-8"), "user-owned")

        code, st, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-un", "list")
        self.assertEqual(st["installed_apps"], [])

    def test_two_environment_isolation(self):
        code, enq_a, _ = run_cli(
            "--system-data", str(self.data_a), "--env-id", "env-one", "enqueue-install", str(self.v1)
        )
        self.assertEqual(code, 0)
        req_a = enq_a["job"]["request_id"]
        run_cli("--system-data", str(self.data_a), "--env-id", "env-one", "process-next", "--worker-pid", str(os.getpid()))
        run_cli(
            "--system-data", str(self.data_a), "--env-id", "env-one",
            "ack", req_a, "--result", "installed", "--ls-registered", "--ls-registration-id", "ls-a",
        )

        # Env B initializes independently with zero apps and zero jobs.
        code, init_b, _ = run_cli("--system-data", str(self.data_b), "--env-id", "env-two", "init")
        self.assertEqual(code, 0)
        code, list_b, _ = run_cli("--system-data", str(self.data_b), "--env-id", "env-two", "list")
        self.assertEqual(code, 0)
        self.assertEqual(list_b["env_id"], "env-two")
        self.assertEqual(list_b["installed_apps"], [])
        self.assertEqual(list_b["jobs"], [])

        # Env A's request ID does not exist in env B.
        code, st_b, _ = run_cli(
            "--system-data", str(self.data_b), "--env-id", "env-two",
            "status", "--request-id", req_a,
        )
        self.assertEqual(code, 1)
        self.assertEqual(st_b["stage"], "system-rejected")

        # Env B cannot uninstall an app installed only in env A.
        code, un_b, _ = run_cli(
            "--system-data", str(self.data_b), "--env-id", "env-two",
            "enqueue-uninstall", "com.example.Demo",
        )
        self.assertEqual(code, 1)
        self.assertEqual(un_b["stage"], "system-rejected")

        # Env A remains completely intact.
        code, list_a, _ = run_cli("--system-data", str(self.data_a), "--env-id", "env-one", "list")
        self.assertEqual(len(list_a["installed_apps"]), 1)
        self.assertEqual(list_a["installed_apps"][0]["ls_registration_id"], "ls-a")

    def test_wsapple_system_ipa_dispatch(self):
        result = subprocess.run(
            [
                "pwsh", "-NoProfile", "-File", str(REPO_ROOT / "wsapple.ps1"),
                "system-ipa", "--system-data", str(self.data_a), "--env-id", "env-ps", "init",
            ],
            capture_output=True,
            text=True,
            timeout=30,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        payload = json.loads(result.stdout)
        self.assertTrue(payload["ok"])
        self.assertEqual(payload["env_id"], "env-ps")


if __name__ == "__main__":
    unittest.main()
