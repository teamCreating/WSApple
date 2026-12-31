# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline tests for the Phase 5A evidence collector. No firmware or runtime needed."""
from contextlib import redirect_stderr, redirect_stdout
from hashlib import sha256
from io import StringIO
import json
from pathlib import Path
import plistlib
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import phase5a
import idroid_services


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


def uikit_launch(name):
    path = f"/Applications/{name}.app/{name}"
    bundle = phase5a.APP_IDS[name]
    spawn = (f"pc=23fd900f8 posix_spawn[244] 1 2 3 4 5 path={path} spawn-launch=3 "
             "app-container=matched home=1 system-application-image-category=14 "
             "ipc=boot-copy port=1c03 task=100 pid=38 host-pid=54420 suspended=0 -> 0\n")
    job = ("pc=23fd8802c write[4] 3 500501b20 9fcom.apple.xpc.launchd|2026-12-20 17:16:04.947018 "
           f"(user/501/UIKitApplication:{bundle}[6335][rb-legacy] [38]) <Notice>: service spawned with pid 38\n")
    return path, bundle, spawn, job, image(38, path, 61)


def icon_save(name, size):
    folder = "/var/mobile/Library/SpringBoard"
    tmp = f"{folder}/(A Document Being Saved By SpringBoard)"
    return (f"pc=a open[5] 11 40100000 0 path={folder} -> 5\n"
            f"pc=a mkdir[136] 12 1c0 path={tmp} -> 0\n"
            f"pc=a open[5] 13 40100000 0 path={tmp}/ -> 6\n"
            f"pc=a openat_dprotected_np[218] 6 14 a02 4 0 1b6 ffffffff path={name} -> 9\n"
            f"pc=a write[4] 9 15 {size:x} -> {size:x}\n"
            "pc=a fsync[95] 9 -> 0\n"
            f"pc=a renameat[465] 6 16 5 17 path={name} path={name} -> 0\n")


MSG = "pc=23fd83cd0 mach_msg2_trap[-47] 17ffffdc40 "
ITERATOR = (MSG + "200000003 f480001513 140300000703 b4400000000 140300000001 30 0 "
            "io-iterator=3403 wake=3303 service=0 mig=2884 ndr=3 arg0=0 arg1=1310720 kr=0 -> 0\n")
REQUEST = MSG + "403304003 6880131513 160300003b03 1117000000603 160300000004 6c 0 -> waiting thread=1\n"
REPLY = MSG + "400000001 2880000012 4503 111d400000000 1 0 0 -> 0\n"
DISPLAY = (MSG + "400304003 1800131513 160300003803 5b917500000603 160300000000 44 0 "
           "ipc=send port=3803 id=5b9175 size=24 kr=0 -> waiting thread=1\n")
STOP = "stop pc=18959fa54 lr=18959fa54 thread=1 sp=17ffffe0e0 fp=17ffffe120\n"
DISPLAY_REPLY = (MSG + "400000001 3c00000012 48103 5b91d900000000 0 0 0 "
                 "ipc=send port=48103 id=5b91d9 size=60 kr=0 -> 0\n")
DISPLAY_RECEIVE = (" ipc=recv port=1603 id=5b91d9 size=60 kr=0 sender=111  audit-pid=45 audit-uid=501 "
                   "audit-gid=501 audit-version=57 resumed thread=1 -> 0\n")


CA_SEND = (MSG + "400000003 6c80131513 190300004303 9d0a00000603 190300000005 98 0 "
           "ipc=send port=4303 id=9d0a size=108 kr=0 -> waiting thread=1\n")
CA_FAILED = CA_SEND.replace("0 -> waiting thread=1", "1000000a -> 1000000a")
CA_REQUEST = (" ipc=recv port=20303 id=9d0a size=112 kr=0 sender=113  audit-pid=15 audit-uid=501 "
              "audit-gid=501 audit-version=16  ipc=ool size=87 resumed thread=35 -> 0\n")
CA_REPLY = (MSG + "400000001 7880000012 24c03 9d6e00000000 2 0 0 "
            "ipc=send port=24c03 id=9d6e size=120 kr=0 -> 0\n")
CA_RECEIVE = (" ipc=recv port=1903 id=9d6e size=120 kr=0 sender=111  audit-pid=45 audit-uid=501 "
              "audit-gid=501 audit-version=57 resumed thread=1 -> 0\n")


PANEL = "system-panel pid=45 version=57 token=1 surface=42 size=2x2 sequence=1\n"
SCANOUT = PANEL.replace("system-panel", "system-scanout")
WAKE = "window-hid queue-wake port=7a03\n"
DEVICE = "window-hid pid=45 version=57 device=1403 enabled=1\n"
WINDOW_IMAGE = PROXY_IMAGE + BACK_IMAGE.replace("pc=", DEVICE + "pc=")
HID_MATCH = (MSG + "200000003 cc80001513 1a0300000703 b4400000000 1a0300000001 30 0 "
             "io-iterator=3c03 wake=3b03 service=1403 mig=2884 ndr=3 arg0=0 arg1=1310720 kr=0 -> 0\n")
HID_OPEN = (MSG + "200000003 5080001513 1a0300001403 b2e00000000 1a0300000002 3c 0 "
            "io-connection=4603 wake=0 service=1403 mig=2862 ndr=3 arg0=0 arg1=1245184 kr=0 -> 0\n")
HID_MAP = (MSG + "200000003 4880001513 1a0300004603 b2f00000000 1a0300000001 3c 0 "
           "mig=2863 ndr=3 arg0=0 arg1=1245184 kr=0 -> 0\n")
HID_NOTIFY = (MSG + "200000003 3c80001513 4e0300004603 b3300000000 4e0300000001 2c 0 "
              "mig=2867 ndr=3 arg0=0 arg1=1310720 kr=0 -> 0\n")
PIXELS = b"\x12\x34\x56\xff" * 3 + b"\x12\x34\x57\xff"
BITMAP = (struct.pack("<2sIHHI", b"BM", 70, 0, 0, 54) +
          struct.pack("<IiiHHIIiiII", 40, 2, -2, 1, 32, 0, 16, 0, 0, 0, 0) + PIXELS)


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

    def test_uikit_spawn_failures_are_separate_from_service_attempts(self):
        path = "/Applications/Setup.app/Setup"
        failed = (f"pc=23fd900f8 posix_spawn[244] 1 2 3 4 5 path={path} spawn-launch=3 "
                  "unsupported-spawn-policy=additional-attributes spawn-mac=2/2 -> errno 2d\n")
        job = ("pc=23fd8802c write[4] 3 500 9dcom.apple.xpc.launchd|2026-12-20 16:53:15.703049 "
               "(user/501/UIKitApplication:com.apple.purplebuddy[c6ec][rb-legacy]) <Error>: "
               f"Service could not initialize: posix_spawn({path}) failed, error 0x2d - Operation not supported\n")
        log = self.folder / "startup.stderr.log"
        first = len(STARTUP.splitlines()) + 1
        wrong = (job.replace("501/", "502/") + job.replace("c6ec", "other") +
                 job.replace("purplebuddy", "Spotlight") + failed.replace("launch=3", "launch=1") +
                 failed.replace("spawn-launch", "path=/Applications/Spotlight.app/Spotlight spawn-launch") +
                 failed.replace(" -> errno", " -> 0 pc=10 -> errno") + failed.replace(path, path + ".old"))
        log.write_text(STARTUP + failed + job + wrong, encoding="utf-8")
        report = phase5a.inspect_boot(self.folder, [UUID])
        self.assertEqual(report["applications"], {"com.apple.purplebuddy": {
            "path": path, "attempts": [{"spawnLine": first, "errno": 45, "failure": "unsupportedPolicy",
                                       "policy": "additional-attributes"}],
            "launchdFailures": [{"line": first + 1, "errno": 45}]}})
        self.assertEqual(set(report["services"]), set(phase5a.SERVICES))
        self.assertFalse(report["targetImagesVerified"])

    def test_uikit_no_container_launch_is_tracked(self):
        path, bundle, spawn, job, worker = uikit_launch("Preferences")
        workers = self.folder / "workers"
        workers.mkdir()
        (workers / "38.stderr.log").write_text(worker, encoding="utf-8")
        first = len(STARTUP.splitlines()) + 1
        none_spawn = spawn.replace("app-container=matched", "app-container=none")
        (self.folder / "startup.stderr.log").write_text(STARTUP + none_spawn + job, encoding="utf-8")
        report = phase5a.inspect_boot(self.folder, [UUID])
        self.assertEqual(report["applications"].get(bundle, {}).get("attempts", []), [{
            "spawnLine": first, "pid": 38, "launchdLine": first + 1, "imageVerified": True,
            "worker": "workers/38.stderr.log", "version": 61, "imageLine": 1, "dyldLine": 2}])
        mismatch = (f"pc=23fd900f8 posix_spawn[244] 1 2 3 4 5 path={path} spawn-launch=3 "
                    "app-container=home-mismatch -> errno d\n")
        (self.folder / "startup.stderr.log").write_text(STARTUP + mismatch, encoding="utf-8")
        report = phase5a.inspect_boot(self.folder, [UUID])
        self.assertEqual(report["applications"].get(bundle, {}).get("attempts", []), [{
            "spawnLine": first, "errno": 13, "failure": "app-container=home-mismatch"}])

    def test_uikit_direct_launch_needs_matching_job_and_worker(self):
        path, bundle, spawn, job, worker = uikit_launch("Setup")
        workers = self.folder / "workers"
        workers.mkdir()

        def inspect(events, trace=worker, identifiers=(UUID,)):
            (self.folder / "startup.stderr.log").write_text(STARTUP + events, encoding="utf-8")
            (workers / "38.stderr.log").write_text(trace, encoding="utf-8")
            report = phase5a.inspect_boot(self.folder, identifiers)
            self.assertFalse(report["targetImagesVerified"])
            return report["applications"].get(bundle, {}).get("attempts", [])

        first = len(STARTUP.splitlines()) + 1
        self.assertEqual(inspect(spawn + job), [{
            "spawnLine": first, "pid": 38, "launchdLine": first + 1, "imageVerified": True,
            "worker": "workers/38.stderr.log", "version": 61, "imageLine": 1, "dyldLine": 2}])
        self.assertFalse(inspect(spawn + job, identifiers=())[0]["imageVerified"])
        for events in (job + spawn, spawn + job + job, spawn + spawn + job, spawn + job.replace("[38]", "[39]"),
                       spawn + job.replace(bundle, "com.apple.Spotlight"), spawn + job.replace("501/", "0/"),
                       spawn.replace("matched", "rejected") + job, spawn.replace("category=14", "category=0") + job):
            self.assertFalse(any(row["imageVerified"] for row in inspect(events)))
        for trace in ("", worker.splitlines()[0], worker + worker, worker.replace("gid=501", "gid=0"),
                      worker.replace("platform=1", "platform=0"), worker.replace("parent=1", "parent=2"),
                      worker.replace(path, path + ".old"), worker.replace(" f 26 ", " f 27 ")):
            self.assertFalse(inspect(spawn + job, trace)[0]["imageVerified"])

        # Both SpringBoard line numbers are local to its worker, including in the
        # older capture where a different thread's syscall follows live=0.
        launch = (f"pc=23a posix_spawn[244] 0 path={phase5a.RBS} task=100 pid=10 host-pid=10 suspended=0 -> 0\n"
                  "com.apple.xpc.launchd| (system/com.apple.runningboardd [10]) <Notice>: service spawned with pid 10\n")
        adopt = "ipc=boot-adopt port=1103 task="
        rbs = (adopt + "108\n" + image(10, phase5a.RBS, 23).replace("=501", "=0") +
               " ipc=recv port=5103 id=40000000 size=192 kr=0 sender=114  audit-pid=15 audit-uid=501 audit-gid=501 "
               "audit-version=16  ipc=aux size=40 worker=3 flags=6e4002 events=1\n" +
               MSG + "500040001 280000012 15103 2000000000000000 1 0 0 vector=332+0/0+0 "
               "ipc=broker-task-copy pid=38 version=61 ipc=send port=15103 id=20000000 size=332 kr=0 -> 0\n")
        send = (MSG + "500100231 200131513 b70300003703 4000000000000603 0 56ff0000000000 0 "
                "vector=192+40/0+0 ipc=send port=3703 id=40000000 size=192 kr=0 -> 0\n")
        reply = (" ipc=recv port=b703 id=20000000 size=336 kr=0 sender=108  audit-pid=10 audit-uid=0 audit-gid=0 "
                 "audit-version=23  ipc=broker-task-received pid=38 version=61 live=1resumed thread=2 -> 0\n")
        direct = (" ipc=recv port=3903 id=77494e74 size=104 kr=0 sender=136  audit-pid=38 audit-uid=501 "
                  "audit-gid=501 audit-version=61 worker=7 flags=6e4006 events=1\n")
        board = adopt + "114\n" + SPRING_IMAGE + send + reply + direct

        def evidence(sb=board, broker=rbs, app=adopt + "136\n" + worker):
            (workers / "15.stderr.log").write_text(sb, encoding="utf-8")
            (workers / "10.stderr.log").write_text(broker, encoding="utf-8")
            return inspect(launch + spawn + job, app)[0].get("firstTaskNameReply")

        self.assertEqual(evidence(), {"springBoardLine": 5, "live": True, "firstAppAuditLine": 6})
        other = send.replace("b7030000", "b8030000").replace("192", "524")
        self.assertEqual(evidence(board.replace(reply, other + reply)),
                         {"springBoardLine": 6, "live": True, "firstAppAuditLine": 7})
        for overlap in (send, other.replace("b8030000", "b7030000"),
                        " ipc=recv port=b703 id=20000000 size=96 kr=0\n"):
            self.assertIsNone(evidence(board.replace(reply, overlap + reply)))
        earlier = board.replace("1resumed thread=2", "0pc=23fd88d84 fcntl[92] 7 5a 31ecadc08")
        self.assertEqual(evidence(earlier + send + reply), {"springBoardLine": 5, "live": False, "firstAppAuditLine": 6})
        for invalid in (board.replace("size=336", "size=332") + send + reply, board.replace("sender=136", "sender=135"),
                        board.replace("audit-version=23", "audit-version=24"), board.replace("audit-gid=501", "audit-gid=0"),
                        board.replace(reply, STOP + reply), board.replace("-> 0", "-> 1"), board + SPRING_IMAGE,
                        board.replace("b7030000", "b8030000"), board.replace("sender=108", "sender=109")):
            self.assertIsNone(evidence(invalid))
        for invalid in (rbs.replace("sender=114", "sender=115"), rbs.replace("size=332 kr=0", "size=332 kr=1"),
                        rbs.replace("version=61", "version=62"), rbs + rbs):
            self.assertIsNone(evidence(broker=invalid))
        self.assertIsNone(evidence(app=worker))

    def quartzcore_evidence(self, tx, rx, name="Setup", proxy=None, startup=STARTUP):
        workers = self.folder / "workers"
        workers.mkdir(exist_ok=True)
        adopt = "ipc=boot-adopt port=1103 task=111\n"
        if proxy is None:
            proxy = adopt + PROXY_IMAGE + adopt + BACK_IMAGE
        _, bundle, spawn, job, worker = uikit_launch(name)
        (self.folder / "startup.stderr.log").write_text(startup + spawn + job, encoding="utf-8")
        (workers / "38.stderr.log").write_text(adopt.replace("111", "136") + worker + tx, encoding="utf-8")
        (workers / "45.stderr.log").write_text(proxy + rx, encoding="utf-8")
        report = phase5a.inspect_boot(self.folder, [UUID])
        return report["applications"][bundle]["attempts"][0].get("backboardd")

    def test_uikit_quartzcore_sync_requires_two_ordered_audited_sides(self):
        send = MSG + "400000001 4480130013 cc03 9d0900000603 1 0 0 ipc=send port=cc03 id=9d09 size=68 kr=0 -> 0\n"
        wait = MSG + "400000102 0 0 0 12c0300000000 68 3e8 -> waiting thread=1\n"
        reply = (" ipc=recv port=12c03 id=73796e63 size=36 kr=0 sender=111  audit-pid=45 audit-uid=501 "
                 "audit-gid=501 audit-version=57 resumed thread=1 -> 0\n")
        incoming = (MSG + "50300080e 200000000 0 0 a20300000000 2 0 vector=0+0/16384+128 "
                    "ipc=recv port=48703 id=9d09 size=68 kr=0 sender=136  audit-pid=38 audit-uid=501 "
                    "audit-gid=501 audit-version=61  -> 0\n")
        answer = MSG + "400000001 2400000012 4c103 73796e6300000000 0 0 0 ipc=send port=4c103 id=73796e63 size=36 kr=0 -> 0\n"
        client, server = send + wait + reply, incoming + answer
        second, other = client.replace("12c03", "13103"), server.replace("4c103", "4c203")
        evidence = self.quartzcore_evidence
        rows = [{"send9d09Line": 4, "waitLine": 5, "receive9d09Line": 7, "sendSyncLine": 9, "receiveSyncLine": 6},
                {"send9d09Line": 7, "waitLine": 8, "receive9d09Line": 10, "sendSyncLine": 11, "receiveSyncLine": 9}]
        self.assertEqual(evidence(client + second, incoming + "pc=abc trap[-3] -> 1\n" + answer + other),
                         {"pid": 45, "version": 57, "quartzCoreSync": rows})
        # Numeric port names can coincide across processes.
        self.assertIn("quartzCoreSync", evidence(client, server.replace("4c103", "cc03").replace("48703", "12c03")))
        work = "resumed thread=34 -> 0\npc=a trap[-3] -> 1234\n"
        work += wait.replace("12c03", "11503").replace("thread=1", "thread=34")
        self.assertEqual(evidence(send + wait + work + reply, server)["quartzCoreSync"],
                         [dict(rows[0], sendSyncLine=8, receiveSyncLine=9)])
        for interruption in ("resumed thread=1 -> 10004003\n", wait, wait.replace("thread=1", "thread=34"),
                             reply.replace("id=73796e63", "id=71").replace("thread=1", "thread=34")):
            self.assertIsNone(evidence(send + wait + interruption + reply, server))
        for bad in (send + reply, send + wait, wait + send + reply, client + send, client + client,
                    client.replace("4480", "4481"), client.replace("603 1 0", "603 0 0"),
                    client.replace("port=cc03", "port=cd03"), client.replace("port=12c03", "port=12d03"),
                    client.replace("12c03", "cc03"), client.replace("3e8", "3e7"), client.replace("kr=0", "kr=1"),
                    client.replace("resumed thread=1", "resumed thread=2"), client.replace("sender=111", "sender=112"),
                    client.replace("pid=45", "pid=46"), client.replace("version=57", "version=58"),
                    client.replace("uid=501", "uid=0"), client.replace("size=36", "size=40"), send + STOP + wait + reply):
            self.assertIsNone(evidence(bad, server), bad)
        for bad in (answer + incoming, incoming, server + answer, incoming + incoming + answer, server + other,
                    server.replace("sender=136", "sender=111"), server.replace("pid=38", "pid=39"),
                    server.replace("version=61", "version=62"), server.replace("gid=501", "gid=0"),
                    server.replace("2400000012", "2400000013"), server.replace("size=68", "size=72"),
                    server.replace("4c103", "48703"), server.replace("port=4c103", "port=4c203"),
                    server.replace("-> 0", "-> 1"), incoming + STOP + answer):
            self.assertIsNone(evidence(client, bad), bad)
        self.assertIsNone(evidence(client + second, server + server))
        self.assertIsNone(evidence(client + client, server + other))
        self.assertIsNone(evidence(client + second.replace("cc03", "cd03"), server + other))
        self.assertIsNone(evidence(client + second, server + other.replace("48703", "48803")))
        commit = MSG + "400000001 4800130013 cc03 9c4200000603 0 0 0 ipc=send port=cc03 id=9c42 size=72 kr=0 -> 0\n"
        received = incoming.replace("9d09", "9c42").replace("68", "72")
        baseline = evidence(commit, received)
        self.assertIn("quartzCore9c42", baseline)
        self.assertIn("quartzCoreSync", evidence(commit + client, received + server))
        self.assertEqual(evidence(commit + client.replace("cc03", "cd03"), received + server), baseline)
        self.assertEqual(evidence(commit + client, received + incoming), baseline)
        self.assertNotIn("quartzCoreSync", evidence(commit + client, server + received))

    def test_uikit_quartzcore_requires_same_local_ports_and_ordered_deliveries(self):
        adopt = "ipc=boot-adopt port=1103 task=111\n"
        back = adopt + PROXY_IMAGE + adopt + BACK_IMAGE
        first = MSG + "400000001 8e480130013 ca03 9c4200000603 1 0 0 ipc=send port=ca03 id=9c42 size=2276 kr=0 -> 0\n"
        second = MSG + "400000001 4800130013 ca03 9c4200000603 0 0 0 ipc=send port=ca03 id=9c42 size=72 kr=0 -> 0\n"
        last = MSG + "400000001 1800130013 ca03 9d0b00000603 0 0 0 ipc=send port=ca03 id=9d0b size=24 kr=0 -> 0\n"
        vector = MSG + "50300080e 200000000 0 0 9e0300000000 2 0 vector=0+0/16384+128"
        packet = (" ipc=recv port=47903 id=9c42 size=2276 kr=0 sender=136  audit-pid=38 audit-uid=501 "
                  "audit-gid=501 audit-version=61 ")
        one = vector + packet + " -> 0\n"
        prefix = packet.replace("2276", "72") + "pc=abc "
        two = prefix + "_kernelrpc_mach_port_deallocate_trap[-18] 103 48003 -> 0\n"
        end = packet.replace("9c42", "9d0b").replace("2276", "24") + "resumed thread=35 -> 0\n"
        client, server = first + second + last, one + two + end

        def evidence(tx=client, rx=server, **kwargs):
            return self.quartzcore_evidence(tx, rx, **kwargs)

        commits = {"pid": 45, "version": 57, "quartzCore9c42": [
            {"bytes": 2276, "sendLine": 4, "receiveLine": 7}, {"bytes": 72, "sendLine": 5, "receiveLine": 8}]}
        both = dict(commits, quartzCore9d0b={"sendLine": 6, "receiveLine": 9})
        self.assertEqual(evidence(), both)
        self.assertEqual(evidence(name="Preferences"), both)
        for syscall in ("trap[-3] -> a044205905c", "madvise[75] 50049c000 4000 7 -> 0"):
            self.assertEqual(evidence(rx=one + prefix + syscall + "\n"), commits)
        self.assertIsNone(evidence(name="InputUI"))
        self.assertIsNone(evidence(proxy=back.replace("uid=501", "uid=0")))
        self.assertIsNone(evidence(startup=STARTUP + STARTUP))
        for invalid in (first, STOP + client, client + first, client.replace("8e48", "8e58"),
                        client.replace("ca03 id", "cb03 id"), client.replace("00000603 1", "00000603 0"),
                        client.replace("kr=0", "kr=1"), client.replace("-> 0", "-> 1"),
                        first.replace("ca03", "cb03") + second + last, last + first + second):
            self.assertIsNone(evidence(tx=invalid))
        for invalid in (two + one + end, one + end, server + two, one + two.rstrip() + two + end,
                        one + STOP + two, server.replace("kr=0", "kr=1"),
                        server.replace("sender=136", "sender=111"), server.replace("audit-version=61", "audit-version=62"),
                        server.replace("pid=38", "pid=39"), server.replace("gid=501", "gid=0"), server.replace("72", "80"),
                        one + two.replace("47903", "48903") + end, server.replace("-> 0", "-> 1")):
            self.assertIsNone(evidence(rx=invalid))
        for missing in ("", end + end, end.replace("24", "28"), end.replace("47903", "48903"), end.replace("61", "62")):
            self.assertEqual(evidence(rx=one + two + missing), commits)
        self.assertEqual(evidence(tx=first + second + last.replace("ca03", "cb03")), commits)

        # Two 24C69 queue retries. Only the successful enqueue has a send line.
        wait = second.replace("ipc=send", "ipc=send-wait").replace(" kr=0 -> 0", " -> waiting thread=34")
        retry = " ipc=send port=ca03 id=9c42 size=72 kr=0"
        resume = "resumed thread=34 -> 0\n"
        work = ("pc=23fd83a7c workq_kernreturn[368] 100 31ee82b80 2 0 "
                "change(id=12803 filter=-8 flags=196 fflags=700020e qos=800020ff err=0) "
                "change(id=500125800 filter=-17 flags=7 fflags=1 qos=0 err=0) -> 0\n")
        queued = packet.replace("2276", "72")
        worker = queued + "worker=10 flags=3e0000 events=1\n"
        mutex = "pc=23fd8a0d8 psynch_mutexwait[301] 5004e2fb0 30000000402 300 3 20a0 -> waiting thread=8\n"
        grant = queued + "resumed thread=8 -> 403\n"
        tx = wait + retry + work + resume + wait + retry + resume
        rx = worker + mutex + grant
        self.assertEqual(evidence(tx, rx)["quartzCore9c42"], [
            {"bytes": 72, "sendLine": 5, "receiveLine": 7}, {"bytes": 72, "sendLine": 8, "receiveLine": 9}])

        # Setup can park a complex commit before dropping the CoverSheet context.
        wait92 = (MSG + "400000001 5c80130013 ca03 9c4200000603 1 0 0 "
                  "ipc=send-wait port=ca03 id=9c42 size=92 -> waiting thread=1\n")
        retry92 = " ipc=send port=ca03 id=9c42 size=92 kr=0resumed thread=1 -> 0\n"
        worker92 = worker.replace("size=72", "size=92")
        parked = wait92 + retry92
        paired = evidence(parked + last + parked.replace("ca03", "ce03"),
                          worker92 + end + worker92.replace("47903", "4a903"))
        self.assertEqual(paired["quartzCore9c42"], [{"bytes": 92, "sendLine": 5, "receiveLine": 7}])
        self.assertEqual(paired["quartzCoreResumed9c42"], [{"bytes": 92, "sendLine": 8, "receiveLine": 9}])
        for invalid in (wait92.replace("5c8", "480") + retry92, wait92.replace("0603 1", "0603 0") + retry92,
                        wait92.replace("size=92", "size=72") + retry92, wait92 + retry92.replace("92", "72"),
                        wait92 + retry92.replace("ca03", "ce03"), wait92 + retry92.replace("thread=1", "thread=2"),
                        wait92 + retry92.replace("kr=0", "kr=1"), retry92):
            self.assertIsNone(evidence(invalid, worker92))
        self.assertIsNone(evidence(parked, worker))

        for invalid in (retry + resume, wait, wait + wait + retry + resume, wait + retry + work,
                        wait + retry + resume.replace("34", "35"), wait + retry.replace("kr=0", "kr=1") + resume,
                        wait + retry.replace("ca03", "cb03") + resume, wait + retry + work + "resumed thread=34 -> 1\n"):
            self.assertIsNone(evidence(invalid, worker))
        for invalid in (grant, mutex + grant.replace("403", "503"), mutex.replace("thread=8", "thread=9") + grant):
            self.assertIsNone(evidence(second, invalid))
        owner6 = "pc=23fd8a0d8 psynch_mutexwait[301] 50058d098 f4000000f502 f400 6 20a0 -> waiting thread=10\n"
        grant6 = queued + "resumed thread=10 -> f503\n"
        self.assertEqual(evidence(second, owner6 + grant6)["quartzCore9c42"][0]["receiveLine"], 8)
        self.assertIsNone(evidence(second, owner6.replace(" 6 ", " 0 ") + grant6))

        # A successful dequeue can share its line with the result of an
        # unrelated ulock_wait2. Only an outstanding matching wait qualifies.
        ulock = "pc=23fd83ae4 ulock_wait2[544] 1050002 1eddf972c 5e02 0 0 -> waiting thread=9\n"
        sent92 = second.replace("4800", "5c00").replace("72", "92")
        received92 = packet.replace("2276", "92") + "resumed thread=9 -> 1\n"
        self.assertEqual(evidence(sent92, ulock + received92)["quartzCore9c42"], [
            {"bytes": 92, "sendLine": 4, "receiveLine": 8}])
        for invalid in (received92, ulock + "resumed thread=9 -> 0\n" + received92,
                        ulock.replace("thread=9", "thread=8") + received92,
                        ulock.replace("1050002", "1050001") + received92,
                        ulock + received92.replace("-> 1", "-> 2"),
                        ulock + received92.replace("kr=0", "kr=1"),
                        ulock + received92.replace("version=61", "version=62")):
            self.assertIsNone(evidence(sent92, invalid))

        short = second.replace("4800", "3c00").replace("72", "60")
        delivered = one.replace("2276", "60")
        self.assertEqual(len(evidence(short * 128, delivered * 128)["quartzCore9c42"]), 128)
        self.assertIsNone(evidence(short * 129, delivered * 129))
        large = first.replace("8e48", "29108").replace("2276", "10512")
        other = packet.replace("47903", "42003").replace("9c42", "10000000").replace("2276", "1136")
        joined = packet.replace("2276", "10512") + other + "worker=8 flags=6e4004 events=1\n"
        self.assertEqual(evidence(large + last, joined)["quartzCore9c42"], [
            {"bytes": 10512, "sendLine": 4, "receiveLine": 7}])
        for invalid in (other.replace("42003", "47903"), other.replace("1136", "1132"),
                        other.replace("sender=136", "sender=137"), other.replace("version=61", "version=62")):
            self.assertIsNone(evidence(large, joined.replace(other, invalid)))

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

    def test_first_run_resource_directories(self):
        paths = Path(__file__).resolve().parents[1] / "tools/firmware/phase5a.paths"
        extra = paths.read_text(encoding="utf-8").splitlines()
        self.assertEqual(len(extra), len(set(extra)))
        for relative in ("Base.lproj/Default.storyboardc", "Metadata.appintents",
                         "Extensions/PhoneFocus.appex/Metadata.appintents"):
            self.assertIn("Applications/MobilePhone.app/" + relative, extra)
        for extension in ("Extensions/PhoneFocus.appex", "PlugIns/SpotlightIndexExtension.appex",
                          "PlugIns/VoicemailMessageNotificationExtension.appex"):
            self.assertIn(f"Applications/MobilePhone.app/{extension}/_CodeSignature", extra)
        # The extractor does not recurse into these resource directories.
        for bundle in ("AboutSettings", "AccessibilitySettings", "AccountSettingsUI", "AmbientSettings",
                       "AppearanceSettings", "BatteryUsageUI", "BluetoothSettings", "ControlCenterSettings",
                       "DateAndTime", "DisplayAndBrightness", "FocusSettings", "GameCenterSettings",
                       "HomeScreenSettings", "InternationalSettings", "KeyboardSettings", "KeyboardSettingsBundle",
                       "NotificationsSettings", "PasscodeAndBiometricsSettingsPref", "PrivacyAndSecuritySettings",
                       "ScreenTimeSettings", "SoundsAndHaptics", "SpotlightSetting", "VPNPreferences",
                       "WallpaperSettings", "WiFiSettings", "iCloudPreferences"):
            directory = f"System/Library/PreferenceBundles/{bundle}.bundle"
            self.assertIn(directory, extra)
            self.assertIn(directory + "/_CodeSignature", extra)
        for device in ("iPhone", "iPad"):
            directory = ("System/Library/PreferenceBundles/NotificationsSettings.bundle/"
                         f"PriorityNotifications~{device}.ca")
            self.assertIn(directory, extra)
            self.assertIn(directory + "/assets", extra)
        accessibility = "System/Library/PrivateFrameworks/AccessibilitySettingsUI.framework"
        self.assertIn(accessibility, extra)
        self.assertIn(accessibility + "/_CodeSignature", extra)
        for mode in ("Dark", "Light"):
            self.assertIn(f"System/Library/PreferenceBundles/WallpaperSettings.bundle/"
                          f"Wallpaper-Lock-Screen-Tutorial-{mode}.ca/assets", extra)
        for framework in ("NotesEditor", "NotesUI"):
            directory = f"System/Library/PrivateFrameworks/{framework}.framework"
            self.assertIn(directory, extra)
            self.assertIn(directory + "/Base.lproj", extra)
        for framework in ("PhotosUICore", "PhotosUIPrivate", "PhotoLibraryServices", "PhoneKit"):
            self.assertIn(f"System/Library/PrivateFrameworks/{framework}.framework", extra)
        self.assertIn("System/Library/PrivateFrameworks/CallsDialer.framework/Assets.car", extra)
        # linkd opens the schema database when chronod resolves the default
        # AppIntent of the Photos widget, even with extension metadata present.
        self.assertIn("System/Library/PrivateFrameworks/AppIntentSchemas.framework/"
                      "AppIntentSchemas.sqlite", extra)
        # WidgetKit needs the intent definition in each bundle, even though
        # both already contain a registered executable and Info.plist.
        private = "System/Library/PrivateFrameworks/"
        calendar = private + "CalendarWidget.framework"
        for bundle in (calendar, calendar + "/PlugIns/IntentsExtension.appex"):
            for resource in ("Base.lproj", "CalendarWidgetIntents.loctable", "Localizable.loctable"):
                self.assertIn(f"{bundle}/{resource}", extra)
        self.assertIn(private + "CalendarLink.framework/Metadata.appintents", extra)
        for resource in ("Assets.car", "Localizable.loctable"):
            self.assertIn(private + "CalendarUIKit.framework/" + resource, extra)
        for directory in ("LifecyclePolicy", "LifecyclePolicy/DomainAttributes"):
            self.assertIn("System/Library/" + directory, extra)
        for directory in ("TextInput_en.bundle", "TextInput_mul.bundle", "TextInput_zh.bundle"):
            self.assertIn("System/Library/TextInput/" + directory, extra)
        # UIContinuousPathIntroductionView creates a player item from the
        # appearance-specific movie when the keyboard is first shown.
        for appearance in ("Light", "Dark"):
            self.assertIn("System/Library/PrivateFrameworks/UIKitCore.framework/Artwork.bundle/"
                          f"UIKeyboardContinuousPathIntroduction{appearance}.mov", extra)
        for bundle in ("PassKitUIFoundation.framework", "LocalAuthenticationPrivateUI.framework",
                       "TextInput.framework", "TextInputUI.framework", "Lexicon.framework",
                       "UIKitCore.framework/Keyboard-default.plist",
                       "SpringBoardUIServices.framework", "SpringBoard.framework/en.lproj",
                       "SetupAssistantSupportUI.framework", "SetupAssistantSupportUI.framework/Hello",
                       "SetupAssistantSupportUI.framework/HelloText", "SetupAssistantSupportUI.framework/Welcome",
                       "WiFiKitUI.framework", "ManagedConfiguration.framework", "DeviceManagement.framework",
                       "DeviceManagement.framework/DMDEffectivePolicies.momd",
                       "DeviceManagement.framework/DMDConfigurationDatabaseModel.momd"):
            self.assertIn("System/Library/PrivateFrameworks/" + bundle, extra)

    def test_d27_setup_and_home_resources(self):
        paths = Path(__file__).resolve().parents[1] / "tools/firmware/phase5a.paths"
        extra = set(paths.read_text(encoding="utf-8").splitlines())
        for role in ("Default", "Snapshots"):
            renderer = f"Applications/WidgetRenderer_{role}.app"
            self.assertIn(renderer, extra)
            self.assertIn(renderer + "/Base.lproj/LaunchScreen.storyboardc", extra)
            self.assertIn(renderer + "/_CodeSignature", extra)
        for framework in ("WidgetRenderer", "ChronoKit", "ChronoUIServices"):
            directory = f"System/Library/PrivateFrameworks/{framework}.framework"
            self.assertIn(directory, extra)
            self.assertIn(directory + "/_CodeSignature", extra)
        for size in ("default", "medium", "large"):
            preview = f"Applications/Setup.app/LTR-Light-{size}~iphone.ca"
            self.assertIn(preview, extra)
            self.assertIn(preview + "/assets", extra)
        # Only Phone is an installed app on this OS volume. Keep the other
        # Dock bundles in the directory LaunchServices scans for placeholders.
        self.assertIn("Applications/MobilePhone.app", extra)
        for app in ("MobileSafari", "MobileSMS", "Music"):
            self.assertIn(f"System/Library/AppPlaceholders/{app}.app", extra)
            self.assertNotIn(f"Applications/{app}.app", extra)
        for framework in ("OnBoardingKit", "Settings", "SettingsFoundation", "SettingsHostUI", "PhotosSwiftUICore"):
            self.assertIn(f"System/Library/PrivateFrameworks/{framework}.framework", extra)
        self.assertIn("Library/Wallpaper/DefaultWallpapers~iphone.plist", extra)
        self.assertIn("Library/Wallpaper/Collections/Collections~iphone.plist", extra)
        collection = "Library/Wallpaper/Collections/iOS_17~iphone.wallpaperCollection"
        size = "390w-844h@3x~iphone"
        wallpaper = f"{collection}/Wallpapers/7565.iOS_17-{size}.wallpaper"
        self.assertIn(collection, extra)
        self.assertIn(wallpaper, extra)
        for layer in ("Background", "Floating"):
            animation = f"{wallpaper}/7565.iOS_17_{layer}-{size}.ca"
            self.assertIn(animation, extra)
            self.assertIn(animation + "/assets", extra)

    def test_direct_keybag_worker_does_not_verify_the_user_service(self):
        workers = self.folder / "workers"
        workers.mkdir()
        label = "com.apple.mobile.keybagd"
        path = phase5a.SERVICES[label]
        spawn = f"pc=123 posix_spawn[244] 0 path={path} spawn-attr=256 pid=6 host-pid=1500 suspended=1 -> 0\n"
        root = image(6, path, 7).replace("uid=501 gid=501", "uid=0 gid=0")
        log = self.folder / "startup.stderr.log"
        worker = workers / "6.stderr.log"
        log.write_text(STARTUP + spawn, encoding="utf-8")
        worker.write_text(root + "private diagnostic\npc=123 exit[1] 47 -> 0\n", encoding="utf-8")
        service = phase5a.inspect_boot(self.folder, [UUID])["services"][label]
        self.assertFalse(service["imageVerified"])
        self.assertEqual(service["attempts"], [])
        self.assertEqual(service["directLaunches"], [{
            "pid": 6, "version": 7, "spawnLine": len(STARTUP.splitlines()) + 1,
            "imageLine": 1, "dyldLine": 2, "exitLine": 4, "exitCode": 71}])
        for bad in (image(6, path, 7), root.replace("pid=6", "pid=9"), root + root,
                    root.replace("platform=1", "platform=0"), root.replace(path, SPRING)):
            worker.write_text(bad, encoding="utf-8")
            self.assertNotIn("directLaunches", phase5a.inspect_boot(self.folder, [UUID])["services"][label])
        worker.write_text(root, encoding="utf-8")
        log.write_text(STARTUP + spawn + spawn, encoding="utf-8")
        self.assertNotIn("directLaunches", phase5a.inspect_boot(self.folder, [UUID])["services"][label])

    def test_application_support_images(self):
        workers = self.folder / "workers"
        workers.mkdir()
        startup = STARTUP
        budd = "com.apple.purplebuddy.budd"
        labels = ("com.apple.systemstatusd", "com.apple.analyticsd", "com.apple.iconservices.iconservicesagent",
                  budd, "com.apple.dmd", "com.apple.sleepd", "com.apple.managedconfiguration.profiled",
                  "com.apple.mobile.keybagd", "com.apple.applekeystored", "com.apple.pluginkit.pkd",
                  "com.apple.distnoted.xpc.daemon", "com.apple.followupd", "com.apple.configd")
        paths = Path(__file__).resolve().parents[1] / "tools/firmware/phase5a.paths"
        extra = paths.read_text(encoding="utf-8").splitlines()
        self.assertIn("usr/libexec/seputil", extra)
        self.assertNotIn("usr/libexec/init_data_protection", extra)
        self.assertEqual(phase5a.SERVICES[budd], "/System/Library/PrivateFrameworks/SetupAssistant.framework/budd")
        self.assertEqual(phase5a.SERVICES["com.apple.pluginkit.pkd"], "/usr/libexec/pkd")
        self.assertEqual(phase5a.SERVICES["com.apple.distnoted.xpc.daemon"], "/usr/sbin/distnoted")
        self.assertEqual(phase5a.SERVICES["com.apple.followupd"],
                         "/System/Library/PrivateFrameworks/CoreFollowUp.framework/followupd")
        self.assertNotIn(budd, phase5a.TARGETS)
        for framework in ("MobileKeyBag.framework", "AppleKeyStore.framework",
                          "PlugInKitDaemon.framework"):
            self.assertIn("System/Library/PrivateFrameworks/" + framework, extra)
        for pid, label in enumerate(labels, 31):
            executable = phase5a.SERVICES[label]
            frameworks = (budd, "com.apple.sleepd", "com.apple.followupd")
            resource = executable.rsplit("/", 1)[0] if label in frameworks else executable
            self.assertIn(resource.lstrip("/"), extra)
            proxy = pid != 31
            program = phase5a.PROXY if proxy else executable
            kind = "xpcproxy" if proxy else "service"
            startup += (f"pc=23a posix_spawn[244] 0 path={program} task=100 pid={pid} host-pid={pid+1000} suspended=0 -> 0\n"
                        f"com.apple.xpc.launchd| (user/501/{label} [{pid}]) <Notice>: {kind} spawned with pid {pid}\n")
            trace = image(pid, phase5a.PROXY, pid+1) if proxy else ""
            (workers / f"{pid}.stderr.log").write_text(trace + image(pid, executable, pid+2), encoding="utf-8")
        (self.folder / "startup.stderr.log").write_text(startup, encoding="utf-8")
        report = phase5a.inspect_boot(self.folder, [UUID])
        self.assertFalse(report["targetImagesVerified"])
        for label in labels:
            self.assertTrue(report["services"][label]["imageVerified"])

    def test_verified_image_milestones(self):
        workers = self.folder / "workers"
        workers.mkdir()
        wireless = "com.apple.wirelessperceptiond"
        startup = STARTUP + (
            f"pc=23a posix_spawn[244] 0 path={phase5a.PROXY} task=100 pid=25 host-pid=1010 suspended=0 -> 0\n"
            f"com.apple.xpc.launchd| (user/501/{wireless} [25]) <Notice>: xpcproxy spawned with pid 25\n")
        (self.folder / "startup.stderr.log").write_text(startup, encoding="utf-8")
        (workers / "25.stderr.log").write_text(image(25, phase5a.PROXY, 28) +
            image(25, "/usr/libexec/wirelessperceptiond", 39) + REQUEST, encoding="utf-8")
        (workers / "15.stderr.log").write_text(SPRING_IMAGE + DISPLAY + image(15, "/other", 71) + DISPLAY,
                                              encoding="utf-8")
        marker, dyld = BACK_IMAGE.splitlines(keepends=True)
        (workers / "45.stderr.log").write_text(PROXY_IMAGE + REQUEST + marker + REPLY + dyld +
            ITERATOR + REQUEST + REPLY + "frame[0]=123\n" + STOP + "frame[0]=18959f99c\nframe[1]=2cf406d9c\n"
            "frame[3]=123\nframe[2]=456\n", encoding="utf-8")
        report = phase5a.inspect_boot(self.folder, [UUID])
        self.assertTrue(report["targetImagesVerified"])
        services = report["services"]
        self.assertTrue(services[wireless]["imageVerified"])
        self.assertNotIn("milestones", services[wireless]["attempts"][0])
        self.assertEqual(services["com.apple.SpringBoard"]["attempts"][0]["milestones"],
                         {"displaySend5b9175": [{"line": 3, "trap": "waiting"}]})
        self.assertEqual(services["com.apple.backboardd"]["attempts"][0]["milestones"], {
            "ioIterator2884": [{"line": 7, "trap": "0"}],
            "hidRequest70000": [{"line": 8, "trap": "waiting"}],
            "hidReply70100": [{"line": 9, "trap": "0"}],
            "stop": {"line": 11, "pc": "0x18959fa54", "frames": [
                {"line": 12, "pc": "0x18959f99c"}, {"line": 13, "pc": "0x2cf406d9c"}]},
        })

    def test_display_reply_and_delivery_are_separate(self):
        events = {}
        phase5a.record_milestone(events, 1, DISPLAY_REPLY.rstrip())
        self.assertEqual(events, {"displayReply5b91d9": [{"line": 1, "trap": "0"}]})
        phase5a.record_milestone(events, 2, DISPLAY_RECEIVE.rstrip())
        self.assertEqual(events["displayReceive5b91d9"], [{"line": 2, "senderPid": 45, "senderVersion": 57}])

    def test_rejects_failed_and_misplaced_milestones(self):
        worker = self.folder / "45.stderr.log"
        for invalid in (BACK_IMAGE.replace("pid=45", "pid=46"), BACK_IMAGE.replace("f 2d ", "f 2e "),
                        BACK_IMAGE.replace("platform=1", "platform=0"), BACK_IMAGE.replace(BACK, "/other")):
            worker.write_text(PROXY_IMAGE + invalid + REQUEST + STOP, encoding="utf-8")
            self.assertNotIn("milestones", phase5a.inspect_worker(worker, 45, BACK, True))
        bad = [
            ITERATOR.replace("kr=0", "kr=5"), ITERATOR.replace(" -> 0", " -> errno 4e"),
            ITERATOR.replace("io-iterator=3403", "io-iterator=0"), ITERATOR.replace("b44", "b43"),
            ITERATOR.replace("f480001513", "f400001513"), ITERATOR.replace("140300000001", "140300000000"),
            REQUEST.replace("waiting thread=1", "1000000a"), REQUEST.replace("403304003", "403304002"),
            REQUEST.replace("160300003b03 1117000000603", "1117000000603 160300003b03"),
            REQUEST.replace(" ->", " ipc=send port=3b03 id=11170 size=104 kr=1000000a ->"),
            REPLY.replace(" -> 0", " -> 10004004"), "guest output " + REPLY,
            DISPLAY.replace("kr=0", "kr=5"), DISPLAY.replace("port=3803", "port=4703"),
            DISPLAY_REPLY.replace("3c00000012", "4000000012"), DISPLAY_REPLY.replace(" -> 0", " -> waiting thread=1"),
            DISPLAY_RECEIVE.replace(" -> 0", " -> 10004004"), DISPLAY_RECEIVE.replace("audit-pid=45", "audit-pid=0"),
            DISPLAY_RECEIVE.replace("id=5b91d9", "id=47"), "guest output " + DISPLAY_RECEIVE,
            DISPLAY.replace("5b917500000603", "5b917600000603"), "frame[0]=123\n",
            "guest output " + STOP, STOP.replace("pc=", "bogus="),
        ]
        worker.write_text(PROXY_IMAGE + BACK_IMAGE + "".join(bad), encoding="utf-8")
        self.assertEqual(phase5a.inspect_worker(worker, 45, BACK, True)["milestones"], {})

    def test_quartzcore_send_requires_the_verified_client_and_matching_trap(self):
        worker = self.folder / "15.stderr.log"
        debug = CA_FAILED.replace("ipc=send", "ipc=unsupported-descriptor kind=kernel disposition=19 ipc=send")
        bad = [CA_FAILED.replace("1000000a ->", "0 ->"), CA_FAILED.replace("-> 1000000a", "-> 0"),
               CA_SEND.replace("4303 id", "4403 id"), CA_SEND.replace("190300000005", "170300000005"),
               CA_SEND.replace("190300000005", "190300000004"), CA_SEND.replace("6c80131513", "7080131513"),
               CA_SEND.replace("size=108", "size=112"), CA_SEND.replace("9d0a00000603", "9d2900000603"),
               CA_SEND.replace("400000003", "400000001"), "guest " + CA_SEND]
        marker, dyld = SPRING_IMAGE.splitlines(keepends=True)
        worker.write_text(marker + CA_SEND + dyld + CA_FAILED + debug + "".join(bad) +
                          "pc=11 exit[1] 0 -> 0\n" + CA_SEND, encoding="utf-8")
        result = phase5a.inspect_worker(worker, 15, SPRING, False)
        self.assertEqual(result["milestones"], {"quartzCore9d0a": [{"invalidRightLine": 4}, {"invalidRightLine": 5}]})
        worker.write_text(SPRING_IMAGE.replace("uid=501", "uid=0") + CA_SEND, encoding="utf-8")
        self.assertEqual(phase5a.inspect_worker(worker, 15, SPRING, False)["milestones"], {})

    def test_quartzcore_reply_requires_both_verified_workers(self):
        workers = self.folder / "workers"
        workers.mkdir()
        (self.folder / "startup.stderr.log").write_text(STARTUP, encoding="utf-8")

        def inspect(client, server, back=PROXY_IMAGE + BACK_IMAGE):
            (workers / "15.stderr.log").write_text(SPRING_IMAGE + client, encoding="utf-8")
            (workers / "45.stderr.log").write_text(back + server, encoding="utf-8")
            report = phase5a.inspect_boot(self.folder, [UUID])
            return report["services"]["com.apple.SpringBoard"]["attempts"][0]["milestones"]

        client, server = CA_SEND + CA_RECEIVE, CA_REQUEST + CA_REPLY
        sent = {"quartzCore9d0a": [{"sendLine": 3}]}
        correlated = {"quartzCore9d0a": [{"sendLine": 3, "receive9d6eLine": 4, "resumeLine": 4, "backboardd": {
            "pid": 45, "version": 57, "receive9d0aLine": 5, "send9d6eLine": 6}}]}
        self.assertEqual(inspect(client, server), correlated)
        vector = client.replace("400000003 6c80131513", "500000003 280131513").replace(
            "98 0 ipc=send", "2 0 vector=108+40/152+128 ipc=send")
        with_aux = server.replace(" ipc=ool", " ipc=aux size=40  ipc=ool")
        self.assertEqual(inspect(vector, with_aux)["quartzCore9d0a"][0],
                         dict(correlated["quartzCore9d0a"][0], auxBytes=40))
        self.assertEqual(inspect(vector, with_aux.replace("size=87", "size=75")),
                         inspect(vector, with_aux))
        self.assertEqual(inspect(client, with_aux), sent)
        self.assertEqual(inspect(client, server.replace("size=87", "size=124")), correlated)
        self.assertEqual(inspect(client, server.replace("size=87", "size=75")), correlated)
        self.assertEqual(inspect(client, server.replace("size=87", "size=88")), sent)
        self.assertEqual(inspect(client, server.replace("resumed thread=35 -> 0",
                                                       "worker=1 flags=3e0000 events=1")), correlated)
        self.assertEqual(inspect(vector, with_aux.replace("size=87", "size=124")),
                         {"quartzCore9d0a": [{"sendLine": 3, "auxBytes": 40}]})
        self.assertEqual(inspect(vector, server), {"quartzCore9d0a": [{"sendLine": 3, "auxBytes": 40}]})
        self.assertEqual(inspect(vector.replace("108+40", "108+48"), with_aux), {})
        self.assertEqual(inspect(vector.replace("500000003", "400000003"), with_aux), {})
        serial = inspect(client * 2, server + server.replace("24c03", "24d03"))["quartzCore9d0a"]
        self.assertEqual([event["backboardd"]["send9d6eLine"] for event in serial], [6, 8])
        self.assertEqual(inspect(client * 2, server * 2), {"quartzCore9d0a": [{"sendLine": 3}, {"sendLine": 5}]})
        # The 24C69 trace can resume the waiting thread several lines after dequeue.
        detached = client.replace("resumed thread=1 -> 0", "pc=27 workq_kernreturn[368] 100 2 -> 0")
        event = server.replace("resumed thread=35 -> 0", "pc=28 kevent_qos[374] 0 0 -> 0")
        correlated["quartzCore9d0a"][0]["resumeLine"] = 6
        self.assertEqual(inspect(detached + "resumed thread=9 -> 0\nresumed thread=1 -> 0\n", event), correlated)
        self.assertEqual(inspect(CA_RECEIVE + CA_SEND, server), {"quartzCore9d0a": [{"sendLine": 4}]})
        for bad in (CA_SEND, detached, detached + "resumed thread=1 -> 10004004\n",
                    client.replace("port=1903", "port=1803"),
                    client.replace("resumed thread=1", "resumed thread=2"), client.replace("audit-pid=45", "audit-pid=46"),
                    client.replace("version=57", "version=46"), client.replace("-> 0", "-> 10004004"),
                    CA_SEND + " resumed thread=1 -> 10004004\n" + CA_RECEIVE):
            with self.subTest(client=bad):
                self.assertEqual(inspect(bad, server), sent)
        for bad in (CA_REQUEST, CA_REPLY + CA_REQUEST, server * 2, CA_REQUEST + server,
                    server.replace("audit-pid=15", "audit-pid=16"), server.replace("version=16", "version=17"),
                    server.replace("size=112", "size=108"), server.replace("port=24c03", "port=24b03"),
                    server.replace("7880000012", "7880000013"), server.replace("size=120", "size=116"),
                    server.replace("kr=0", "kr=5"), server.replace("ipc=send port=24c03 id=9d6e size=120 kr=0 ", "")):
            with self.subTest(server=bad):
                self.assertEqual(inspect(client, bad), sent)
        self.assertEqual(inspect(client, server, PROXY_IMAGE + BACK_IMAGE.replace("platform=1", "platform=0")), sent)
        self.assertEqual(inspect(CA_FAILED + CA_RECEIVE, server), {"quartzCore9d0a": [{"invalidRightLine": 3}]})

    def test_quartzcore_vector_and_scheduler_dequeue_replay(self):
        workers = self.folder / "workers"
        workers.mkdir()
        (self.folder / "startup.stderr.log").write_text(STARTUP, encoding="utf-8")

        def paired(client, request):
            (workers / "15.stderr.log").write_text(SPRING_IMAGE + client, encoding="utf-8")
            (workers / "45.stderr.log").write_text(PROXY_IMAGE + BACK_IMAGE + request + CA_REPLY, encoding="utf-8")
            report = phase5a.inspect_boot(self.folder, [UUID])
            events = report["services"]["com.apple.SpringBoard"]["attempts"][0]["milestones"]["quartzCore9d0a"]
            return [row for row in events if "backboardd" in row]

        vector = CA_SEND.replace("400000003 6c80131513", "500000003 280131513").replace(
            "98 0 ipc=send", "2 0 vector=108+40/152+128 ipc=send")
        aux = CA_REQUEST.partition("resumed")[0].replace(" ipc=ool", " ipc=aux size=40  ipc=ool")
        trap = MSG + "50300080e 200000000 0 0 9c0300000000 2 0 vector=0+0/16384+128" + aux + " -> 0\n"
        worker = "worker=2 flags=6e4004 events=1\n"
        sibling = (" ipc=recv port=2b603 id=10000000 size=320 kr=0 sender=113  audit-pid=15 audit-uid=501 "
                   "audit-gid=501 audit-version=16  ipc=aux size=40 " + worker)
        client = vector + CA_RECEIVE
        for request in (trap, aux + sibling):
            self.assertEqual(paired(client, request)[0]["backboardd"]["receive9d0aLine"], 5)
        for bad in (trap.replace("50300080e", "50300080f"), trap.replace("16384", "3072"),
                    trap.replace(" -> 0", " -> 10004004"), trap.replace("size=40", "size=41"),
                    aux + sibling.replace("2b603", "20303"), aux + sibling.replace("sender=113", "sender=112"),
                    aux + sibling.replace("version=16", "version=17"), aux + sibling.replace("kr=0", "kr=1"),
                    aux + sibling.replace("10000000", "9d0a"), aux + sibling.replace("10000000", "9d6e"),
                    aux + "pc=21 trap[-3] -> 0" + CA_REQUEST, aux + sibling.rstrip() + sibling):
            with self.subTest(request=bad):
                self.assertFalse(paired(client, bad))

        detached = CA_SEND + CA_RECEIVE.replace("resumed thread=1 -> 0\n", worker)
        resumed = "resumed thread=1 -> 0\n"
        self.assertEqual(paired(detached + resumed, CA_REQUEST)[0]["resumeLine"], 5)
        for suffix in ("", "resumed thread=2 -> 0\n", "resumed thread=1 -> 10004004\n"):
            self.assertFalse(paired(detached + suffix, CA_REQUEST))

        other = (MSG + "507000806 200000000 fa0300000000 0 fa0300000000 2 ffffffff "
                 "vector=0+0/3072+128 -> waiting thread=35\n")
        mixed = client.replace("resumed thread=1", "resumed thread=35")
        row = paired(other + mixed + other + resumed, trap)[0]
        self.assertEqual((row["receive9d6eLine"], row["resumeLine"]), (5, 7))
        for bad in (mixed + other + resumed, other + mixed + resumed, other + mixed + other,
                    (other + mixed + other + resumed).replace("fa03", "1903"),
                    other + mixed + other.replace("fa03", "ab03") + resumed):
            self.assertFalse(paired(bad, trap))

    def test_icon_saves_and_final_preferences_location_are_separate(self):
        (self.folder / "startup.stderr.log").write_text(STARTUP)
        workers = self.folder / "workers"
        workers.mkdir()
        directory = self.folder / "var/mobile/Library/SpringBoard"
        directory.mkdir(parents=True)
        names = ("DesiredIconState.plist", "IconState.plist")
        data = plistlib.dumps({"iconLists": [[], ["private.bundle", {}, "com.apple.Preferences"]]},
                              fmt=plistlib.FMT_BINARY)
        (directory / names[0]).write_bytes(data)
        trace = (SPRING_IMAGE + icon_save("Other.plist", 100) + icon_save(names[0], 100) +
                 icon_save(names[1], 100) + icon_save(names[0], len(data)))
        (workers / "15.stderr.log").write_text(trace)
        report = phase5a.inspect_boot(self.folder, [UUID])
        saves = report["services"]["com.apple.SpringBoard"]["attempts"][0]["milestones"]["iconStateSaves"]
        self.assertEqual(set(saves), set(names))
        self.assertEqual(saves[names[0]]["first"], {"directoryLine": 10, "mkdirLine": 11,
                         "tempDirectoryLine": 12, "openLine": 13, "writeLine": 14,
                         "fsyncLine": 15, "renameLine": 16})
        self.assertEqual(saves[names[0]]["last"], {"renameLine": 30, "bytes": len(data)})
        self.assertEqual(report["preferencesInFinalIconState"], {names[0]: {"pageIndex0": 1, "iconIndex0": 2}})
        volume = self.folder / "separate-data"
        volume.mkdir()
        self.assertNotIn("preferencesInFinalIconState", phase5a.inspect_boot(self.folder, [UUID], data_dir=volume))
        alternate = volume / "mobile/Library/SpringBoard"
        alternate.mkdir(parents=True)
        (alternate / names[0]).write_bytes(data)
        self.assertEqual(phase5a.inspect_boot(self.folder, [UUID], data_dir=volume)["preferencesInFinalIconState"],
                         report["preferencesInFinalIconState"])
        self.assertNotIn("private.bundle", json.dumps(report))
        self.assertNotIn("homeScreen", report)

    def test_reused_layout_requires_verified_springboard_and_complete_read(self):
        (self.folder / "startup.stderr.log").write_text(STARTUP)
        workers = self.folder / "workers"
        workers.mkdir()
        path = self.folder / phase5a.ICON_DIR / "IconState.plist"
        path.parent.mkdir(parents=True)
        data = plistlib.dumps({"iconLists": [["private.bundle", "com.apple.Preferences"]]},
                              fmt=plistlib.FMT_BINARY)
        path.write_bytes(data)
        read = (f"pc=a open[5] ff 4 0 path=/{phase5a.ICON_DIR}/IconState.plist -> c\n"
                "pc=b fstat64[339] c aa -> 0\n"
                f"pc=c read[3] c bb {len(data):x} -> {len(data):x}\n"
                "pc=d close[6] c -> 0\n")

        def inspect(trace):
            (workers / "15.stderr.log").write_text(trace)
            return phase5a.inspect_boot(self.folder, [UUID])

        trace = SPRING_IMAGE + read
        report = inspect(trace)
        evidence = report["services"]["com.apple.SpringBoard"]["attempts"][0]["milestones"]
        self.assertNotIn("iconStateSaves", evidence)
        self.assertEqual(evidence["iconStateLoad"]["bytes"], len(data))
        self.assertEqual(report["preferencesInFinalIconState"], {
            "IconState.plist": {"pageIndex0": 0, "iconIndex0": 1}})
        self.assertNotIn("private.bundle", json.dumps(report))
        for bad in (SPRING_IMAGE + STOP + read, read + SPRING_IMAGE, trace.replace("uid=501", "uid=0"),
                    trace.replace("read[3] c", "read[3] d"), trace.replace("close[6] c", "close[6] d"),
                    trace.replace("IconState.plist", "Other.plist"), trace.replace(f"-> {len(data):x}", "-> 1")):
            self.assertNotIn("preferencesInFinalIconState", inspect(bad))
        path.write_bytes(data + b"x")
        self.assertNotIn("preferencesInFinalIconState", inspect(trace))

    def test_icon_saves_require_verified_directory_write_sync_and_rename(self):
        worker = self.folder / "15.stderr.log"
        save = icon_save("IconState.plist", 100)
        for trace in (save + SPRING_IMAGE, SPRING_IMAGE + STOP + save,
                      SPRING_IMAGE + "pc=a exit[1] 0 -> 0\n" + save,
                      SPRING_IMAGE.replace("uid=501", "uid=0") + save,
                      SPRING_IMAGE.replace("platform=1", "platform=0") + save,
                      SPRING_IMAGE + save.replace("pc=a mkdir", "pc=a close[6] 5 -> 0\npc=a mkdir"),
                      *(SPRING_IMAGE + save.replace(old, new) for old, new in (
                          ("Library/SpringBoard", "Library/Other"), ("218] 6", "218] 5"),
                          ("4] 9", "4] 8"), ("64 -> 64", "64 -> 63"), ("95] 9", "95] 7"),
                          ("465] 6", "465] 7"), ("16 5", "16 6"), ("plist -> 0", "plist -> errno 2"),
                          ("IconState.plist -> 0", "DesiredIconState.plist -> 0")))):
            worker.write_text(trace)
            attempt = phase5a.inspect_worker(worker, 15, SPRING, False)
            self.assertNotIn("iconStateSaves", attempt.get("milestones", {}))

    def test_icon_plist_only_accepts_one_direct_preferences_entry(self):
        path = self.folder / "var/mobile/Library/SpringBoard/IconState.plist"
        path.parent.mkdir(parents=True)
        prefs = "com.apple.Preferences"
        def locate():
            return phase5a.preferences_location(self.folder / "var", path.name, path.stat().st_size)

        for pages in (None, [prefs], [[{"iconLists": [[prefs]]}]], [[prefs, prefs]], [[prefs], None]):
            path.write_bytes(plistlib.dumps({"iconLists": pages}, fmt=plistlib.FMT_BINARY))
            self.assertIsNone(locate())
        for raw in (b"bad", b"bplist00" + b"\xff" * 64, b"bplist00" + bytes(1 << 20)):
            path.write_bytes(raw)
            self.assertIsNone(locate())
        path.write_bytes(plistlib.dumps({"iconLists": [[prefs]]}, fmt=plistlib.FMT_BINARY))
        self.assertEqual(locate(), {"pageIndex0": 0, "iconIndex0": 0})
        self.assertIsNone(phase5a.preferences_location(self.folder / "var", path.name, path.stat().st_size - 1))
        (self.folder / "alias").hardlink_to(path)
        self.assertIsNone(locate())

    def test_launch_services_reports_only_observed_app_files(self):
        path = self.folder / "24.stderr.log"
        lsd = phase5a.SERVICES["com.apple.lsd"]
        extra = (Path(__file__).resolve().parents[1] / "tools/firmware/phase5a.paths").read_text().splitlines()
        for app in ("InputUI", "Preferences", "Setup", "Spotlight"):
            self.assertIn(f"Applications/{app}.app", extra)
        for name in ("en.lproj", "LaunchScreen.storyboardc"):
            self.assertIn(f"Applications/Setup.app/{name}", extra)
        proxy, service = image(24, phase5a.PROXY, 37), image(24, lsd, 38)
        info = "pc=23fd89790 open[5] 31ed84206 4 0 path=/Applications/Spotlight.app/Info.plist -> 4\n"
        program = info.replace("Info.plist", "Spotlight")
        prefs = program.replace("Spotlight", "Preferences")
        setup = info.replace("Spotlight", "Setup") + program.replace("Spotlight", "Setup").replace(" 4 0 ", " 100 0 ")

        def inspect(trace):
            path.write_text(trace, encoding="utf-8")
            return phase5a.inspect_worker(path, 24, lsd, True).get("applicationOpens")

        self.assertEqual(inspect(proxy + service + info + info + program + prefs),
                         {"Spotlight": {"infoLine": 5, "executableLine": 7}, "Preferences": {"executableLine": 8}})
        self.assertEqual(inspect(proxy + service + setup + prefs + program.replace("Spotlight", "InputUI")),
                         {"Setup": {"infoLine": 5, "executableLine": 6}, "Preferences": {"executableLine": 7},
                          "InputUI": {"executableLine": 8}})
        for trace in (proxy + info + service, proxy + service + STOP + info,
                      proxy + service.replace("platform=1", "platform=0") + info,
                      proxy + service + info.replace("-> 4", "-> errno 2"),
                      proxy + service + prefs.replace("/Preferences.app/", "/Setup.app/"),
                      proxy + service + setup.replace("/Setup.app/", "/setup.app/"),
                      proxy + service + program.replace("/Spotlight.app/", "/Preferences.app/")):
            self.assertIsNone(inspect(trace))

    def test_launch_services_scan_counts_unique_successes_only_in_verified_worker(self):
        path = self.folder / "24.stderr.log"
        lsd = phase5a.SERVICES["com.apple.lsd"]
        proxy, service = image(24, phase5a.PROXY, 37), image(24, lsd, 38)
        info = "pc=23fd89790 open[5] 31ed84206 4 0 path=/Applications/Other.app/Info.plist -> 4\n"
        trim = "boot-idle-trim resident-mib=147 available-mib=8497\n"

        def inspect(trace):
            path.write_text(trace, encoding="utf-8")
            return phase5a.inspect_worker(path, 24, lsd, True)

        report = inspect(proxy + trim + service + trim + info * 2 +
                         info.replace("Other", "Another App") +
                         info.replace("Other", "Failed").replace("-> 4", "-> errno 2") +
                         STOP + trim + info.replace("Other", "Late"))
        self.assertEqual(report["applicationScan"], {
            "distinctInfoPlists": 2, "firstLine": 7, "lastNewLine": 9, "idleTrims": 1})
        self.assertNotIn("applicationOpens", report)
        self.assertNotIn("applicationCacheMarkers", report)
        for trace in (proxy + info + service, proxy + service + STOP + info,
                      proxy + service.replace("platform=1", "platform=0") + info):
            self.assertNotIn("applicationScan", inspect(trace))

    def test_launch_services_tracks_system_bundles_after_application_scan(self):
        path = self.folder / "24.stderr.log"
        lsd = phase5a.SERVICES["com.apple.lsd"]
        trace = image(24, phase5a.PROXY, 37) + image(24, lsd, 38)
        root = "System/Library/ExtensionKit/Extensions"
        for bundle in ("Applications/Demo.app", "System/Library/CoreServices/Demo.app",
                       f"{root}/One.appex", f"{root}/One.appex", f"{root}/Wrong.app",
                       f"{root}/Nested/Two.appex", f"{root}/Two.appex"):
            trace += f"pc=abc open_nocancel[398] ab 4 0 path=/{bundle}/Info.plist -> 4\n"
        path.write_text(trace, encoding="utf-8")
        report = phase5a.inspect_worker(path, 24, lsd, True)
        self.assertEqual(report["applicationScan"]["distinctInfoPlists"], 1)
        self.assertEqual(report["bundleScans"][root], dict(distinctInfoPlists=2, firstLine=7, lastNewLine=11))
        self.assertEqual(report["bundleScans"]["System/Library/CoreServices"]["firstLine"], 6)
        self.assertNotIn("cacheRenameLines", report)

    def test_launch_services_cache_markers_require_paired_values_in_one_observed_store(self):
        workers = self.folder / "workers"
        workers.mkdir()
        path = workers / "24.stderr.log"
        lsd = phase5a.SERVICES["com.apple.lsd"]
        proxy, service = image(24, phase5a.PROXY, 37), image(24, lsd, 38)
        folder = f"var/mobile/Containers/Data/InternalDaemon/{UUID.upper()}/Library/Caches"
        name = "com.apple.LaunchServices-35651616-v2"
        main = self.folder / folder / f"{name}.csstore"
        system = main.with_name("SystemDataOnly-" + main.name)
        main.parent.mkdir(parents=True)

        def rename(stem):
            target = f"/private/{folder}/{stem}"
            return f"pc=ab rename[128] ac ad path={target}(b07870ca~).csstore path={target}.csstore -> 0\n"

        def store(*strings):
            fields = b"".join(struct.pack("<I", len(s)) + s + bytes(-len(s) % 4) for s in strings)
            end = 20 + len(fields)
            return struct.pack("<4sH6xII", b"bdsl", 2, end, end) + fields

        def inspect(trace):
            path.write_text(trace, encoding="utf-8")
            report = phase5a.inspect_worker(path, 24, lsd, True)
            self.assertNotIn("applicationOpens", report)
            self.assertNotIn("private-text", json.dumps(report))
            self.assertNotIn(UUID.upper(), json.dumps(report))
            return report.get("applicationCacheMarkers")

        setup, buddy = b"/Applications/Setup.app/", b"com.apple.purplebuddy"
        prefs, settings = b"/Applications/Preferences.app/", b"com.apple.Preferences"
        commit = rename(main.stem)
        trace = proxy + service + commit
        self.assertIsNone(inspect(trace))
        main.write_bytes(store(setup, buddy, prefs, b"private-text"))
        system.write_bytes(store(prefs, settings, buddy))
        self.assertEqual(inspect(trace + rename(system.stem)), {
            "main": {"renameLine": 5, "apps": ["Setup"]},
            "systemDataOnly": {"renameLine": 6, "apps": ["Preferences"]}})
        volume = self.folder / "separate-data"
        other = volume / main.relative_to(self.folder / "var")
        other.parent.mkdir(parents=True)
        other.write_bytes(store(prefs, settings))
        result = phase5a.inspect_worker(path, 24, lsd, True, data_dir=volume)
        self.assertEqual(result["applicationCacheMarkers"], {"main": {"renameLine": 5, "apps": ["Preferences"]}})
        for invalid in (proxy + commit + service, proxy + service + STOP + commit,
                        trace.replace("uid=501", "uid=0"), trace.replace("platform=1", "platform=0"),
                        trace.replace("-> 0\n", "-> errno 2\n", 1), trace.replace("csstore -> 0", "csstore -> errno 2"),
                        trace.replace(UUID.upper(), "INVALID", 1), trace.replace(name, "Other", 1)):
            self.assertIsNone(inspect(invalid))
        large = store(bytes(3500000), setup, buddy)
        main.write_bytes(large)
        for suffix in ("75e8049", "b07870ca"):
            self.assertEqual(inspect(trace.replace("b07870ca", suffix)),
                             {"main": {"renameLine": 5, "apps": ["Setup"]}})
        for suffix in ("", "b07870ca1", "b07870cz"):
            self.assertIsNone(inspect(trace.replace("b07870ca", suffix)))
        large = store(bytes(7_030_000), setup, buddy)
        main.write_bytes(large)
        self.assertEqual(inspect(trace), {"main": {"renameLine": 5, "apps": ["Setup"]}})
        main.write_bytes(large + bytes(4))
        self.assertIsNone(inspect(trace))
        main.write_bytes(store(bytes(8 << 20), setup, buddy))
        self.assertIsNone(inspect(trace))
        valid = store(setup, buddy)
        for bad in (store(setup, settings), store(prefs, buddy), store(setup, buddy + b".budd"),
                    store(setup + b"Extra/", buddy), store(setup) + store(buddy), b"bad", valid[:-1],
                    valid.replace(b"bdsl", b"bad!"), valid + bytes(1 << 20)):
            main.write_bytes(bad)
            self.assertIsNone(inspect(trace))
        main.write_bytes(valid)
        (self.folder / "alias").hardlink_to(main)
        self.assertIsNone(inspect(trace))

    def test_hid_queue_requires_one_authenticated_exchange(self):
        workers = self.folder / "workers"
        workers.mkdir()
        (self.folder / "startup.stderr.log").write_text(STARTUP, encoding="utf-8")

        def inspect(client, server, back=PROXY_IMAGE + BACK_IMAGE, *, key="ioHidQueue"):
            (workers / "15.stderr.log").write_text(SPRING_IMAGE + client, encoding="utf-8")
            (workers / "45.stderr.log").write_text(back + server, encoding="utf-8")
            report = phase5a.inspect_boot(self.folder, [UUID])
            return report["services"]["com.apple.SpringBoard"]["attempts"][0]["milestones"].get(key)

        call = (MSG + "400304003 3480131513 260300009403 1117f00000603 260300000001 30 0 "
                "ipc=send port=9403 id=1117f size=52 kr=0 -> waiting thread=2\n")
        reply = (" ipc=recv port=2603 id=111e3 size=44 kr=0 sender=111  audit-pid=45 audit-uid=501 "
                 "audit-gid=501 audit-version=57  ipc=entry size=32768 pc=27 trap[-3] -> abc\n")
        resumed = "resumed thread=2 -> 0\n"
        start = (MSG + "400000001 1800130013 9403 1118000000603 0 0 0 "
                 "ipc=send port=9403 id=11180 size=24 kr=0 -> 0\n")
        incoming = (" ipc=recv port=2a403 id=1117f size=52 kr=0 sender=114  audit-pid=15 audit-uid=501 "
                    "audit-gid=501 audit-version=16 worker=6 flags=6e4005 events=1\n")
        entry = (MSG + "200000003 4480001513 2550300000103 12d100000000 2550300000001 40 0 "
                 "memory-entry=0+8000 permission=60003 mig=4817 ndr=0 arg0=0 arg1=1245184 kr=0 -> 0\n")
        sent = (MSG + "400000001 2880000012 2b303 111e300000000 1 0 0 "
                "ipc=send port=2b303 id=111e3 size=40 kr=0 -> 0\n")
        received = incoming.replace("1117f size=52", "11180 size=24")
        other = (incoming + entry + sent + received).replace("=501", "=272").replace("pid=15", "pid=17")
        other = other.replace("2a403", "5703").replace("2b303", "7003").replace("+8000", "+c000")
        client, server = call + reply + resumed, incoming + entry + sent
        # Match the two local conversations, never logd's earlier 48 KiB reply.
        result = inspect(client + start, other + server + received)
        self.assertEqual(result, {"send1117fLine": 3, "receive111e3Line": 4, "resumeLine": 5,
                                  "entryBytes": 32768, "send11180Line": 6, "backboardd": {
                                      "pid": 45, "version": 57, "receive1117fLine": 9, "makeEntry4817Line": 10,
                                      "send111e3Line": 11, "receive11180Line": 12}})
        # A new image after a relaunch must not invalidate the old evidence.
        restarted = (server + received).replace("pid=15", "pid=37").replace("version=16", "version=61")
        restarted = restarted.replace("2a403", "3b703").replace("2b303", "3ce03").replace("sender=114", "sender=135")
        self.assertEqual(inspect(client + start, other + server + received + restarted), result)
        self.assertEqual(inspect(client + start, restarted + server + received), result)
        interleaved = (" ipc=recv port=9c03 id=20000000 size=116 kr=0 sender=100  "
                       "audit-pid=1 audit-uid=0 audit-gid=0 audit-version=1 ")
        together = call + reply.split("pc=27")[0] + interleaved + resumed
        joined = inspect(together + start, server + received)
        self.assertEqual(joined["receive111e3Line"], joined["resumeLine"])
        self.assertIsNone(inspect(together.replace("9c03", "2603"), server))
        self.assertIsNone(inspect(together.replace("thread=2 -> 0", "thread=1 -> 0"), server))
        # A stop is evidence only when present at both ends, in order.
        cancel = start.replace("11180", "11181")
        cancelled = received.replace("11180", "11181")
        stopped = inspect(client + start + cancel, server + received + cancelled)
        self.assertEqual(stopped["send11181Line"], 7)
        self.assertEqual(stopped["backboardd"]["receive11181Line"], 9)
        self.assertNotIn("send11181Line", inspect(client + start + cancel, server + received))
        self.assertNotIn("send11181Line", inspect(client + cancel, server + cancelled))
        # 24C69 can set up another connection on a different thread in the
        # same SpringBoard image. The second reply resumes in the same line.
        second_call = call.replace("9403", "9603").replace("2603", "fb03").replace("thread=2", "thread=35")
        second_reply = reply.replace("2603", "fb03").replace("32768", "147456").replace(
            "pc=27 trap[-3] -> abc", "resumed thread=35 -> 0")
        second = second_call + second_reply + start.replace("9403", "9603")
        second_server = (server + received).replace("2a403", "2c603").replace("2b303", "2ca03").replace(
            "+8000", "+24000")
        both = client + start + second
        paired = other + server + received + second_server
        large = "ioHidQueue144KiB"
        self.assertEqual(inspect(both, paired), result)
        extra = inspect(both, paired, key=large)
        self.assertEqual(extra, {"send1117fLine": 7, "receive111e3Line": 8, "resumeLine": 8,
                                 "entryBytes": 147456, "send11180Line": 9, "backboardd": {
                                     "pid": 45, "version": 57, "receive1117fLine": 13, "makeEntry4817Line": 14,
                                     "send111e3Line": 15, "receive11180Line": 16}})
        self.assertEqual(inspect(both + cancel, paired + cancelled)["send11181Line"], 10)
        self.assertEqual(inspect(both + cancel, paired + cancelled, key=large), extra)
        self.assertIsNone(inspect(client, server, key=large))
        for bad in (client + call + second, call + second + reply + resumed, client + second_call,
                    both.replace("147456", "32768"), both.replace("9603", "9403"),
                    client + second.replace("sender=111", "sender=112"),
                    client + second.replace("version=57", "version=58"),
                    client + second.replace("pid=45", "pid=46"), second + client, both + second):
            with self.subTest(second_client=bad):
                self.assertIsNone(inspect(bad, paired))
                self.assertIsNone(inspect(bad, paired, key=large))
        for bad in (server, incoming + second_server + entry + sent, second_server + server,
                    paired.replace("+24000", "+8000"), paired.replace("2c603", "2a403"),
                    server + second_server.replace("sender=114", "sender=115"),
                    server + second_server.replace("version=16", "version=17"),
                    server + second_server.replace("pid=15", "pid=16"), paired + second_server):
            with self.subTest(second_server=bad):
                self.assertIsNone(inspect(both, bad))
                self.assertIsNone(inspect(both, bad, key=large))
        for bad in (received.replace("2a403", "2c403"), received.replace("sender=114", "sender=115"),
                    received.replace("version=16", "version=17"), received.replace("kr=0", "kr=4")):
            self.assertNotIn("send11180Line", inspect(client + start, server + bad))
        for bad in (start.replace("9403", "9603"), start.replace("kr=0", "kr=4"), start.replace("11180", "11181", 1)):
            self.assertNotIn("send11180Line", inspect(client + bad, server + received))
        self.assertIsNone(inspect(client, server, PROXY_IMAGE))
        for bad in (call, call + reply, call + STOP + reply + resumed, client * 2, call + reply * 2 + resumed,
                    client.replace("00009403", "00009503"), client.replace("port=2603", "port=2703"),
                    client.replace("version=57", "version=46"), client.replace("pid=45", "pid=46"),
                    client.replace("thread=2 -> 0", "thread=3 -> 0"), client.replace("size=44", "size=40"),
                    client.replace("entry size=32768", "entry size=49152"), client.replace("kr=0", "kr=4"),
                    client.replace("thread=2 -> 0", "thread=2 -> 10004004")):
            with self.subTest(client=bad):
                self.assertIsNone(inspect(bad, server))
        for bad in (other, incoming + other + entry + sent, incoming + sent, server * 2, incoming + entry * 2 + sent,
                    server.replace("pid=15", "pid=17"), server.replace("version=16", "version=17"),
                    server.replace("0+8000", "0+c000"), server.replace("60003", "60001"),
                    server.replace("kr=0", "kr=4"), server.replace("2b303", "2a403"), server.replace("size=40", "size=44")):
            with self.subTest(server=bad):
                self.assertIsNone(inspect(client, bad))

    def test_installed_daemon_requires_worker_exec_and_dyld(self):
        workers = self.folder / "workers"
        workers.mkdir()
        label, program = "com.apple.powerd", "/System/Library/CoreServices/powerd.bundle/powerd"
        (self.folder / "startup.stderr.log").write_text(
            STARTUP.replace("com.apple.backboardd", label), encoding="utf-8")
        for target, valid in (("", False), (BACK_IMAGE, False), (image(45, program, 57), True)):
            (workers / "45.stderr.log").write_text(PROXY_IMAGE + target, encoding="utf-8")
            report = phase5a.inspect_boot(self.folder, [UUID], installed={label: program, "idle": "/bin/idle",
                                                                        "com.apple.SpringBoard": "/wrong"})
            self.assertEqual(report["services"][label]["imageVerified"], valid)
            self.assertFalse(report["services"]["idle"]["imageVerified"])
            self.assertEqual(report["services"]["com.apple.SpringBoard"]["path"], SPRING)
            self.assertFalse(report["targetImagesVerified"])

    def test_signal_exits_include_untracked_jobs_without_duplicate_notices(self):
        prefix = "com.apple.xpc.launchd| (system/com.apple.untracked [93]) <Notice>: "
        trap = prefix + "xpcproxy exited due to SIGTRAP\n"
        duplicate = prefix + "exited due to SIGTRAP, ran for 20ms\n"
        kill = prefix.replace("[93]", "[94]") + "service exited due to SIGKILL\n"
        ignored = kill.replace("SIGKILL", "SIGTERM") + trap.replace(" [93]", "")
        (self.folder / "startup.stderr.log").write_text(trap + duplicate + kill + ignored, encoding="utf-8")
        report = phase5a.inspect_boot(self.folder, [UUID])
        self.assertNotIn("com.apple.untracked", report["services"])
        self.assertEqual(report["launchdSignalExits"], [
            dict(label="com.apple.untracked", pid=93, signal="SIGTRAP", line=1),
            dict(label="com.apple.untracked", pid=94, signal="SIGKILL", line=3),
        ])

    def test_sandbox_exits_distinguish_missing_profiles_from_other_aborts(self):
        event = "com.apple.xpc.launchd| (user/501/com.apple.tccd [36]) <Notice>: "
        missing = event + "xpcproxy exited due to OS_REASON_SANDBOX | com.apple.tccd: profile not found\n"
        duplicate = missing.replace("xpcproxy ", "service ")
        other = event.replace("[36]", "[517]") + "exited due to OS_REASON_SANDBOX | other failure\n"
        ignored = missing.replace(" [36]", "") + other.replace("exited due to", "reported")
        (self.folder / "startup.stderr.log").write_text(missing + duplicate + other + ignored, encoding="utf-8")
        report = phase5a.inspect_boot(self.folder, [UUID])
        self.assertEqual(report["launchdSignalExits"], [])
        self.assertEqual(report["launchdSandboxExits"], [
            dict(label="com.apple.tccd", pid=36, line=1, profileNotFound=True),
            dict(label="com.apple.tccd", pid=517, line=3, profileNotFound=False),
        ])

    def test_launchd_crash_matches_spawned_service_once(self):
        workers = self.folder / "workers"
        workers.mkdir()
        (workers / "45.stderr.log").write_text(PROXY_IMAGE + BACK_IMAGE, encoding="utf-8")
        event = "com.apple.xpc.launchd| (user/501/com.apple.backboardd [45]) <Notice>: "
        trap = event + "xpcproxy exited due to SIGTRAP\n"
        wrong = trap.replace("[45]", "[46]") + trap.replace("backboardd", "SpringBoard")
        for suffix, expected in ((wrong, False), (event + "exited due to SIGTERM\n", False),
                                 (trap + event + "exited due to SIGTRAP, ran for 0ms\n", True)):
            (self.folder / "startup.stderr.log").write_text(trap + STARTUP + suffix, encoding="utf-8")
            service = phase5a.inspect_boot(self.folder, [UUID])["services"]["com.apple.backboardd"]
            attempt, = service["attempts"]
            self.assertTrue(attempt["imageVerified"])
            self.assertEqual("crashSignal" in attempt, expected)
            if expected:
                self.assertEqual(attempt["crashSignal"]["signal"], "SIGTRAP")
                self.assertGreater(attempt["crashSignal"]["line"], attempt["launchdLine"])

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

    def run_collector(self, *extra, status=0, timeout=False, panel=False, default_profile=False):
        # Most synthetic roots do not contain the iPhone job inventory.
        if not default_profile and "--disable-missing-jobs" not in extra:
            extra = (*extra, "--service-profile", "full")
        def run(command, *, env, stdout, stderr, **kwargs):
            workers = Path(env["IUWP_BOOT_TRACE_DIR"])
            self.assertEqual(workers, self.evidence / "workers")
            self.assertNotIn("IUWP_BOOT_IPC_TRACE", env)
            self.assertNotIn("IUWP_SUPERVISED", env)
            expected_network = extra[extra.index("--network") + 1] if "--network" in extra else "off"
            self.assertEqual(command[command.index("--network") + 1], expected_network)
            if "--fresh-data-dir" in extra:
                data = Path(extra[extra.index("--fresh-data-dir") + 1])
            elif "--data-dir" in extra:
                data = Path(extra[extra.index("--data-dir") + 1])
            else:
                data = self.evidence / "var"
            self.assertEqual(command[command.index("--system-data") + 1], data)
            self.assertIn("--boot", command)
            self.assertEqual("--idle-exit" in command, default_profile or "--idle-exit" in extra)
            self.assertEqual("--service-policy" in command, default_profile)
            if default_profile:
                self.assertEqual(command[command.index("--service-policy") + 1], self.evidence / "idroid-services.tsv")
            self.assertEqual(env.get("IUWP_BOOT_CPU_HEADROOM"), "1" if "--boot-cpu-headroom" in extra else None)
            if "--boot-metrics" in extra:
                self.assertNotIn("--trace", command)
                self.assertEqual(env["IUWP_BOOT_METRICS"], "1")
                self.assertEqual(env["IUWP_PROFILE_TRANSLATION"], "1")
                self.assertNotIn("IUWP_PROFILE_GUEST", env)
                self.assertNotIn("IUWP_BOOT_ROUTE_ID", env)
                self.assertNotIn("IUWP_BOOT_ROUTE_FILE", env)
            else:
                self.assertIn("--trace", command)
                self.assertNotIn("IUWP_BOOT_METRICS", env)
            self.assertNotIn("--unlimited", command)
            if "--unlimited" in extra:
                self.assertIsNone(kwargs["timeout"])
                self.assertNotIn("--timeout-ms", command)
                self.assertNotIn("--instruction-limit", command)
            else:
                self.assertEqual(kwargs["timeout"], int(command[command.index("--timeout-ms") + 1]) / 1000 + 10)
            (workers / "15.stderr.log").write_text(SPRING_IMAGE, encoding="utf-8")
            trace = PROXY_IMAGE + BACK_IMAGE
            self.assertEqual("--window" in command, "--window" in extra)
            self.assertEqual("--boot-touch-test" in command, "--boot-touch-test" in extra)
            if "--boot-touch-test" in extra:
                touch = self.evidence / "touch"
                self.assertEqual(command[-4:], ["--display", extra[extra.index("--display") + 1],
                                                "--boot-touch-test", touch])
                self.assertNotIn("--frame", command)
                self.assertNotIn("input", kwargs)
                self.assertNotIn("stdin", kwargs)
                touch.mkdir()  # The host, not the collector, owns the new directory.
            elif "--capture-window-frame" in extra:
                self.assertEqual(command[-3:], ["--window", "--frame", self.evidence / "panel.bmp"])
            elif "--window" in extra:
                self.assertEqual(command[-3:], ["--display", extra[extra.index("--display") + 1], "--window"])
                self.assertNotIn("--frame", command)
                trace += SCANOUT + WAKE
            elif "--display" in extra:
                self.assertEqual(command[command.index("--frame") + 1], self.evidence / "panel.bmp")
            else:
                self.assertNotIn("--frame", command)
            if panel:
                (self.evidence / "panel.bmp").write_bytes(BITMAP)
                trace += SCANOUT + SCANOUT.replace("sequence=1", "sequence=2")
            (workers / "45.stderr.log").write_text(trace, encoding="utf-8")
            stdout.write(b"raw\xff")
            stderr.write((STARTUP + (PANEL if panel else "")).encode())
            if "--capture-window-frame" in extra:
                stderr.write(PANEL.replace("system-panel", "system-paint").encode())
            if timeout:
                raise subprocess.TimeoutExpired(command, kwargs["timeout"])
            if status:
                stderr.write(b"iuwp: guest exceeded execution budget\n")
            return subprocess.CompletedProcess(command, status)

        with patch.object(phase5a, "executable_uuids", return_value=[UUID]), patch.object(subprocess, "run", run):
            code = phase5a.main([*self.args, *extra])
        return code, json.loads((self.evidence / "phase5a.json").read_text(encoding="utf-8"))

    def test_cpu_headroom_requires_explicit_host_option(self):
        with patch.dict(phase5a.os.environ, IUWP_BOOT_IPC_RESERVE="1"):
            _, report = self.run_collector("--boot-cpu-headroom")
        self.assertTrue(report["bootCpuHeadroomRequested"])
        self.assertTrue(report["bootIpcReserveRequested"])
        self.assertEqual(report["evidenceMode"], "trace")
        self.assertFalse(report["systemEnv"])
        self.assertEqual(report["bootClockDivisor"], 1)

    def test_expanded_boot_requests_ipc_reserve_by_default(self):
        with patch.dict(phase5a.os.environ):
            phase5a.os.environ.pop("IUWP_BOOT_IPC_RESERVE", None)
            _, report = self.run_collector("--boot-process-limit", "192")
        self.assertTrue(report["bootIpcReserveRequested"])

    def test_expanded_boot_honors_disabled_ipc_reserve(self):
        with patch.dict(phase5a.os.environ, IUWP_BOOT_IPC_RESERVE="0"):
            _, report = self.run_collector("--boot-process-limit", "192")
        self.assertFalse(report["bootIpcReserveRequested"])

    def test_gpu_modes_reject_invalid_or_repeated_options_before_preparation(self):
        for extra in (("--gpu-mode", "cpu"), ("--gpu-mode", "apps", "--gpu-mode", "services")):
            with self.assertRaises(SystemExit), patch.object(subprocess, "run") as run:
                phase5a.main([*self.args, *extra])
            run.assert_not_called()
            self.assertFalse(self.evidence.exists())

    def test_gpu_mode_independent_from_idroid_cache_policy(self):
        with patch.object(phase5a.poster_cache, "refresh") as cache:
            code, report = self.run_collector("--gpu-mode", "services")
        self.assertEqual(code, 0)
        cache.assert_not_called()
        self.assertIsNone(report["posterCache"])
        self.assertEqual(report["gpuMode"], "services")
        self.assertEqual(report["command"][report["command"].index("--gpu-mode") + 1], "services")

    def test_boot_metrics_is_host_only_and_keeps_full_policy(self):
        with patch.dict(phase5a.os.environ, IUWP_PROFILE_GUEST="1", IUWP_BOOT_ROUTE_ID="abc",
                        IUWP_BOOT_ROUTE_FILE="test", IUWP_BOOT_CPU_HEADROOM="1"):
            _, report = self.run_collector("--boot-metrics")
        self.assertEqual(report["evidenceMode"], "metrics")
        self.assertFalse(report["disableMissingJobs"])
        self.assertFalse(report["systemEnv"])
        self.assertEqual(report["bootClockDivisor"], 1)

    def test_standalone_capture_ignores_inherited_session_trace_options(self):
        with patch.dict(phase5a.os.environ, IUWP_BOOT_IPC_TRACE="1", IUWP_SUPERVISED="1", IUWP_BOOT_METRICS="1"):
            code, report = self.run_collector()
            self.assertEqual(code, 0)
            self.assertTrue(report["targetImagesVerified"])
            self.assertEqual(phase5a.os.environ["IUWP_BOOT_IPC_TRACE"], "1")
            self.assertEqual(phase5a.os.environ["IUWP_SUPERVISED"], "1")

    def test_model_labels_are_report_only(self):
        code, report = self.run_collector("--host-model", " workstation A ", "--guest-model", "phone (board)")
        self.assertEqual(code, 0)
        self.assertEqual(report["hostModelLabel"], "workstation A")
        self.assertEqual(report["guestModelLabel"], "phone (board)")
        for value in ("--host-model", "--guest-model", "workstation A", "phone (board)"):
            self.assertNotIn(value, report["command"])

    def test_omitted_model_labels_are_unknown(self):
        code, report = self.run_collector()
        self.assertEqual(code, 0)
        self.assertIsNone(report["hostModelLabel"])
        self.assertIsNone(report["guestModelLabel"])

    def test_blank_model_labels_fail_before_boot(self):
        for flag in ("--host-model", "--guest-model"):
            with self.subTest(flag=flag), self.assertRaises(SystemExit) as error:
                phase5a.main([*self.args, flag, "  "])
            self.assertEqual(error.exception.code, 2)
            self.assertFalse(self.evidence.exists())

    def test_unlimited_window_omits_execution_limits_and_preserves_process_limit(self):
        code, report = self.run_collector("--window", "--display", "393x852@3", "--unlimited",
                                          "--boot-process-limit", "192", "--boot-clock-divisor", "6")
        self.assertEqual(code, 0)
        self.assertTrue(report["window"] and report["unlimited"])
        self.assertIsNone(report["timeoutMs"])
        self.assertIsNone(report["instructionLimit"])
        self.assertFalse(report["timedOut"])
        self.assertEqual(report["bootProcessLimit"], 192)
        command = report["command"]
        self.assertEqual(command[command.index("--boot-process-limit") + 1], "192")

    def test_unlimited_requires_window_and_rejects_explicit_budgets(self):
        window = ("--window", "--display", "2x2")
        with patch.object(subprocess, "run") as run:
            for options in (("--unlimited",), ("--display", "2x2", "--unlimited"),
                            ("--display", "2x2", "--boot-touch-test", "--unlimited"),
                            (*window, "--timeout-ms", "120000", "--unlimited"),
                            (*window, "--unlimited", "--instruction-limit=2000000000"),
                            (*window, "--unlimited", "--timeout-ms=0"),
                            (*window, "--unlimited", "--boot-process-limit", "225"),
                            (*window, "--timeout-ms", "0"), (*window, "--instruction-limit", "-1")):
                with self.subTest(options=options), self.assertRaises(SystemExit) as error:
                    phase5a.main([*self.args, *options])
                self.assertEqual(error.exception.code, 2)
                self.assertFalse(self.evidence.exists())
            run.assert_not_called()

    def test_window_keeps_default_execution_limits(self):
        code, report = self.run_collector("--window", "--display", "2x2")
        self.assertEqual(code, 0)
        self.assertFalse(report["unlimited"])
        self.assertEqual(report["timeoutMs"], 120000)
        self.assertEqual(report["instructionLimit"], 2_000_000_000)
        command = report["command"]
        self.assertEqual(command[command.index("--timeout-ms") + 1], "120000")
        self.assertEqual(command[command.index("--instruction-limit") + 1], "2000000000")

    def test_boot_clock_divisor_is_opt_in_and_keeps_host_timeout(self):
        flag = "--boot-clock-divisor"
        for index, (options, expected) in enumerate((((), 1), ((flag, "1"), 1), ((flag + "=64",), 64))):
            with self.subTest(options=options):
                self.evidence = self.folder / f"clock-{index}"
                self.args[-1] = str(self.evidence)
                code, report = self.run_collector("--timeout-ms", "15001", *options)
                self.assertEqual(code, 0)
                self.assertEqual(report["bootClockDivisor"], expected)
                self.assertEqual(report["timeoutMs"], 15001)
                command = report["command"]
                self.assertEqual(command[command.index("--timeout-ms") + 1], "15001")
                self.assertEqual(command.count(flag), int(bool(options)))
                if options:
                    self.assertEqual(command[command.index(flag) + 1], str(expected))

    def test_boot_clock_divisor_rejects_invalid_or_duplicate_values_before_launch(self):
        flag = "--boot-clock-divisor"
        invalid = ["", "0", "65", "-1", "+1", "1.5", "0x10", "1_0", " 1", "1 ", "\uFF11"]
        with patch.object(subprocess, "run") as run:
            for options in [(flag, v) for v in invalid] + [(flag,), (flag, "2", flag, "2"), (flag + "=1", flag, "3")]:
                with self.subTest(options=options), self.assertRaises(SystemExit) as error:
                    phase5a.main([*self.args, *options])
                self.assertEqual(error.exception.code, 2)
            run.assert_not_called()
        self.assertFalse(self.evidence.exists())

    def test_window_requires_display(self):
        with patch.object(subprocess, "run") as run, self.assertRaises(SystemExit):
            phase5a.main([*self.args, "--window"])
        run.assert_not_called()
        self.assertFalse(self.evidence.exists())

    def test_boot_touch_test_requires_a_headless_display(self):
        with patch.object(subprocess, "run") as run:
            for options in ((), ("--display", "2x2", "--window"), ("--display", "2x2", "--capture-window-frame")):
                with self.subTest(options=options), self.assertRaises(SystemExit) as error:
                    phase5a.main([*self.args, "--boot-touch-test", *options])
                self.assertEqual(error.exception.code, 2)
            run.assert_not_called()
        self.assertFalse(self.evidence.exists())

    def test_boot_touch_test_is_diagnostic_even_with_a_matching_panel(self):
        code, report = self.run_collector("--display", "2x2", "--boot-touch-test", panel=True)
        self.assertEqual(code, 0)
        self.assertTrue(report["targetImagesVerified"])
        self.assertTrue(report["bootTouchTest"])
        self.assertEqual(report["bootTouchTestDir"], str(self.evidence / "touch"))
        self.assertIn("do not verify", report["bootTouchTestLimitation"])
        self.assertEqual(report["network"], "off")
        self.assertEqual(report["display"], "2x2")
        self.assertFalse(report["window"])
        for key in ("panelOutput", "windowPaint", "windowSwipes"):
            self.assertNotIn(key, report)
        for key in ("firstFrame", "homeScreen", "interaction", "phase5A"):
            self.assertEqual(report[key], "unverified")
        report["bootShutdown"] = {"reason": "test-stop", "exitCode": 0, "line": 2}
        self.assertTrue(phase5a.classify_runtime_exit(report)["clean"])
        del report["bootTouchTest"]
        self.assertFalse(phase5a.classify_runtime_exit(report)["clean"])

    def test_bgra8_preserves_first_boot(self):
        code, report = self.run_collector("--prepare-bgra8")
        self.assertEqual(code, 0)
        self.assertTrue(report["preparedBGRA8"])
        self.assertFalse(report["preparedHomePrefs"])
        data = self.evidence / "var"
        pref = data / "Managed Preferences/mobile/.GlobalPreferences.plist"
        self.assertEqual(plistlib.loads(pref.read_bytes()), {"CAEnableDeepFramebuffer": False})
        self.assertEqual(list(data.rglob("*.plist")), [pref])

    def test_full_display_uses_bgra8_without_a_job_plan_or_setup_overrides(self):
        code, report = self.run_collector("--display", "390x844@3")
        self.assertEqual(code, 0)
        self.assertTrue(report["preparedBGRA8"])
        self.assertFalse(report["preparedHomePrefs"])
        direct = self.folder / "direct"
        idroid_services.prepare_full_display(self.root, direct)
        for data in (self.evidence / "var", direct):
            pref = data / "Managed Preferences/mobile/.GlobalPreferences.plist"
            self.assertEqual(plistlib.loads(pref.read_bytes()), {"CAEnableDeepFramebuffer": False})
            self.assertEqual(list(data.rglob("*.plist")), [pref])
            self.assertFalse((data / "iUWP/ios-service-profile").exists())
        custom = plistlib.dumps({"CAEnableDeepFramebuffer": True, "other": 2})
        pref.write_bytes(custom)
        idroid_services.prepare_full_display(self.root, direct)
        self.assertEqual(pref.read_bytes(), custom)
        pref.unlink()
        idroid_services.prepare_full_display(self.root, direct)
        self.assertFalse(pref.exists())
        with self.assertRaises(ValueError):
            idroid_services.prepare_full_display(self.root, self.root / "data")

    def test_prepare_home_prefs_is_opt_in_and_writes_binary_plists(self):
        sys_ver = self.root / "System/Library/CoreServices/SystemVersion.plist"
        sys_ver.parent.mkdir(parents=True, exist_ok=True)
        sys_ver.write_bytes(plistlib.dumps({"ProductBuildVersion": "24C69"}, fmt=plistlib.FMT_XML))
        launchd_cfg = self.root / "System/Library/xpc/launchd.plist"
        launchd_cfg.parent.mkdir(parents=True, exist_ok=True)
        launchd_cfg.write_bytes(plistlib.dumps({"LaunchDaemons": {}}, fmt=plistlib.FMT_XML))

        default_dir = self.folder / "default-home-prefs"
        self.args[-1] = str(default_dir)
        self.evidence = default_dir
        code, default_report = self.run_collector()
        self.assertEqual(code, 0)
        self.assertFalse(default_report["preparedHomePrefs"])
        self.assertFalse(default_report["preparedBGRA8"])
        expected_paths = (
            "mobile/Library/Preferences/com.apple.purplebuddy.plist",
            "Managed Preferences/mobile/com.apple.springboard.plist",
            "Managed Preferences/mobile/.GlobalPreferences.plist",
            "mobile/Library/Preferences/com.apple.migration.plist",
            "preferences/FeatureFlags/Domain/IconServices.plist",
        )
        for rel in expected_paths:
            self.assertFalse((default_dir / "var" / rel).exists())

        seeded_dir = self.folder / "seeded-home-prefs"
        self.args[-1] = str(seeded_dir)
        self.evidence = seeded_dir
        code, seeded_report = self.run_collector("--prepare-home-prefs", "--disable-missing-jobs")
        self.assertEqual(code, 0)
        self.assertTrue(seeded_report["preparedHomePrefs"])
        self.assertIn("purplebuddy", seeded_report["limitation"])
        self.assertIn("EnhancedGlass=false", seeded_report["limitation"])
        self.assertIn("Diagnostic subset.", seeded_report["limitation"])
        buddy = plistlib.loads((seeded_dir / "var" / expected_paths[0]).read_bytes(), fmt=plistlib.FMT_BINARY)
        self.assertTrue(buddy["SetupDone"])
        self.assertTrue(buddy["SetupFinishedAllSteps"])
        self.assertTrue(buddy["ForceNoBuddy"])
        self.assertEqual(buddy["Language"], "en-US")
        self.assertEqual(buddy["Locale"], "en_US")
        sb = plistlib.loads((seeded_dir / "var" / expected_paths[1]).read_bytes(), fmt=plistlib.FMT_BINARY)
        self.assertEqual(sb, {"SBDontLockEver": True, "SBDisallowGlassTime": True})
        gp = plistlib.loads((seeded_dir / "var" / expected_paths[2]).read_bytes(), fmt=plistlib.FMT_BINARY)
        self.assertEqual(gp, {"CAEnableDeepFramebuffer": False})
        migration = plistlib.loads((seeded_dir / "var" / expected_paths[3]).read_bytes(), fmt=plistlib.FMT_BINARY)
        self.assertEqual(migration, {
            "DMLastMigrationResults": {"buildVersion": "24C69", "success": True},
            "DMUserDataDisposition": {
                "EraseIsRapidReturnToService": False,
                "SyntheticDidUpgrade": False,
                "buildVersion": "24C69",
            },
            "LastSystemVersion": "24C69",
        })
        icon_flags = plistlib.loads((seeded_dir / "var" / expected_paths[4]).read_bytes(), fmt=plistlib.FMT_XML)
        self.assertEqual(icon_flags, {
            "EnhancedGlass": {"Enabled": False},
            "debug_placeholder_icons": {"Enabled": False},
            "interior_debug_content": {"Enabled": False},
        })

    def test_system_env_is_forwarded_and_recorded(self):
        env_dir = self.folder / "system-env"
        self.args[-1] = str(env_dir)
        self.evidence = env_dir
        code, report = self.run_collector("--system-env", "RB_DISABLE_GPU=1")
        self.assertEqual(code, 0)
        self.assertEqual(report["systemEnv"], ["RB_DISABLE_GPU=1"])
        idx = report["command"].index("--system-env")
        self.assertEqual(report["command"][idx + 1], "RB_DISABLE_GPU=1")

    def test_window_wake_does_not_prove_display_or_delivery(self):
        code, report = self.run_collector("--window", "--display", "393x852@3")
        self.assertEqual(code, 0)
        self.assertTrue(report["window"])
        self.assertNotIn("panelOutput", report)
        self.assertFalse(report["windowPaint"]["verified"])
        self.assertFalse((self.evidence / "panel.bmp").exists())
        attempt = report["services"]["com.apple.backboardd"]["attempts"][0]
        self.assertEqual(attempt["milestones"], {"windowHidQueueWake": [{"line": 6}]})
        self.assertNotIn("scanoutLine", attempt)
        self.assertNotIn("port=7a03", json.dumps(attempt))
        for key in ("firstFrame", "homeScreen", "interaction", "phase5A", "serviceReadiness"):
            self.assertEqual(report[key], "unverified")
        # Even a matching bitmap and trace cannot turn a window run into a capture.
        (self.evidence / "panel.bmp").write_bytes(BITMAP)
        (self.evidence / "startup.stderr.log").write_text(STARTUP + PANEL, encoding="utf-8")
        self.assertNotIn("panelOutput", phase5a.inspect_boot(self.evidence, [UUID], "2x2", window=True))

    def test_window_capture_matches_only_the_exact_first_paint(self):
        with self.assertRaises(SystemExit):
            phase5a.main([*self.args, "--display", "2x2", "--capture-window-frame"])
        code, report = self.run_collector("--window", "--display", "2x2", "--capture-window-frame", panel=True)
        self.assertEqual(code, 0)
        self.assertTrue(report["panelOutput"]["verified"] and report["windowPaint"]["verified"])
        self.assertEqual(report["firstFrame"], "verified")
        for key in ("homeScreen", "interaction", "phase5A"):
            self.assertEqual(report[key], "unverified")
        paint = PANEL.replace("system-panel", "system-paint")
        for trace in (paint, paint + PANEL, PANEL + PANEL + paint, PANEL + paint.replace("sequence=1", "sequence=2")):
            (self.evidence / "startup.stderr.log").write_text(STARTUP + trace)
            bad = phase5a.inspect_boot(self.evidence, [UUID], "2x2", window=True, capture_window=True)
            self.assertFalse(bad["panelOutput"]["verified"])

    def test_window_swipe_and_touch_drain_use_separate_frame_sequences(self):
        workers = self.folder / "workers"
        workers.mkdir()
        (workers / "15.stderr.log").write_text(SPRING_IMAGE, encoding="utf-8")
        paint = PANEL.replace("system-panel", "system-paint")
        swipe = "window-hid swipe-up sequence=2\n"
        header = WINDOW_IMAGE + HID_MATCH + HID_OPEN + HID_MAP + HID_NOTIFY
        second = SCANOUT.replace("sequence=1", "sequence=2")
        third = SCANOUT.replace("sequence=1", "sequence=3")
        fourth = SCANOUT.replace("sequence=1", "sequence=4")
        drain = WAKE.replace("wake", "drained")
        submitted = header + SCANOUT + second + WAKE + third
        before = len(submitted.splitlines())

        def inspect(worker, markers=paint + swipe):
            (self.folder / "startup.stderr.log").write_text(STARTUP + markers, encoding="utf-8")
            (workers / "45.stderr.log").write_text(worker, encoding="utf-8")
            report = phase5a.inspect_boot(self.folder, [UUID], "2x2", window=True)
            attempt = report["services"]["com.apple.backboardd"]["attempts"][0]
            return report.get("windowSwipes", []), attempt["milestones"].get("windowHidQueueWake", [])

        data = submitted + drain + fourth
        swipes, wakes = inspect(data)
        self.assertEqual(swipes, [{"sequence": 2, "startupLine": len(STARTUP.splitlines()) + 2,
                                   "workerLine": before - 2}])
        self.assertEqual(wakes, [{"line": before - 1, "drainedLine": before + 1,
                                  "firstScanoutAfterDrain": {"sequence": 4, "line": before + 2}}])
        # Touches also come from the mouse. No shared gesture ID exists.
        self.assertEqual(inspect(data, paint), ([], wakes))
        self.assertEqual(len(inspect(data, paint + swipe * 22)[0]), 16)
        last = fourth.replace("sequence=4", "sequence=4294967295")
        self.assertEqual(inspect(submitted + drain + last)[1][0]["firstScanoutAfterDrain"]["sequence"], 0xffffffff)
        self.assertEqual(inspect(header + SCANOUT + second), (swipes, []))
        for marker in (swipe + paint, paint + "guest " + swipe, paint + swipe.replace("=2", "=5"),
                       paint + swipe.rstrip() + " x=123\n"):
            self.assertEqual(inspect(data, marker), ([], wakes))
        for gap in (WAKE, WAKE.replace("hid", "power"), STOP, "pc=ab exit[1] 0 -> 0\n", HID_NOTIFY,
                    "pc=a panel-power=0 end\n", "pc=a withdraw=first end\n", image(45, "/other", 58)):
            for worker in (submitted + gap + drain + fourth, submitted + drain + gap + fourth):
                self.assertNotIn("firstScanoutAfterDrain", inspect(worker)[1][0])
        for tail in (fourth.replace("version=57", "version=58"), fourth.replace("pid=45", "pid=46"),
                     fourth.replace("2x2", "3x2"), fourth + fourth, fourth + second, "system-scanout ?\n"):
            swipes, wakes = inspect(submitted + drain + tail)
            self.assertFalse(swipes)
            self.assertNotIn("firstScanoutAfterDrain", wakes[0])
        self.assertNotIn("firstScanoutAfterDrain", inspect(data.replace(HID_NOTIFY, ""))[1][0])

    def test_window_paint_needs_a_matching_compositor_submission(self):
        workers = self.folder / "workers"
        workers.mkdir()
        (workers / "15.stderr.log").write_text(SPRING_IMAGE + SCANOUT, encoding="utf-8")
        paint = PANEL.replace("system-panel", "system-paint")
        recorded = PROXY_IMAGE + BACK_IMAGE + SCANOUT

        def inspect(marker=paint, worker=recorded, display="2x2"):
            (self.folder / "startup.stderr.log").write_text(STARTUP + marker, encoding="utf-8")
            (workers / "45.stderr.log").write_text(worker, encoding="utf-8")
            report = phase5a.inspect_boot(self.folder, [UUID], display, window=True)
            self.assertNotIn("panelOutput", report)
            return report["windowPaint"]

        self.assertEqual(inspect(), {"verified": True, "pid": 45, "version": 57, "token": 1, "surface": 42,
                                     "width": 2, "height": 2, "sequence": 1, "startupLine": len(STARTUP.splitlines()) + 1,
                                     "worker": "workers/45.stderr.log", "workerLine": 5})
        for bad in (paint + paint, PANEL, paint.replace("surface=42", "surface=7"),
                    paint.replace("sequence=1", "sequence=2"), paint.replace("pid=45", "pid=15")):
            self.assertFalse(inspect(bad)["verified"])
        for bad in (recorded + SCANOUT, recorded.replace("uid=501", "uid=0"), PROXY_IMAGE + BACK_IMAGE,
                    PROXY_IMAGE + BACK_IMAGE + STOP + SCANOUT):
            self.assertFalse(inspect(worker=bad)["verified"])
        self.assertFalse(inspect(display="3x3")["verified"])

    def test_window_wake_requires_the_verified_backboard_image(self):
        def wakes(trace, *, proxy=True, expected=BACK, window=True):
            path = self.folder / "45.stderr.log"
            path.write_text(trace, encoding="utf-8")
            attempt = phase5a.inspect_worker(path, 45, expected, proxy, window=window)
            self.assertNotIn("x=123", json.dumps(attempt))
            return attempt.get("milestones", {}).get("windowHidQueueWake", [])

        self.assertFalse(wakes(PROXY_IMAGE + BACK_IMAGE + WAKE, window=False))
        self.assertFalse(wakes(PROXY_IMAGE + image(45, SPRING, 57) + WAKE, expected=SPRING))
        for marker in (BACK_IMAGE.replace("uid=501", "uid=0"), BACK_IMAGE.replace("platform=1", "platform=0"),
                       BACK_IMAGE.replace("pid=45", "pid=46"), BACK_IMAGE.replace("f 2d ", "f 2e ")):
            self.assertFalse(wakes(PROXY_IMAGE + marker + WAKE))
        invalid = ("guest " + WAKE + WAKE.replace("7a03", "0") + WAKE.replace("7a03", "ffffffff") +
                   WAKE.replace("7a03", "123456789") + WAKE.rstrip() + " x=123\n")
        self.assertFalse(wakes(PROXY_IMAGE + WAKE + BACK_IMAGE.replace("pc=", WAKE + "pc=") + invalid))
        for end in (STOP, "pc=ab exit[1] 0 -> 0\n", image(45, "/other", 58)):
            self.assertFalse(wakes(PROXY_IMAGE + BACK_IMAGE + end + WAKE))
        self.assertEqual(wakes(BACK_IMAGE + WAKE * 20, proxy=False), [{"line": n} for n in range(3, 19)])
        drained = WAKE.replace("queue-wake", "queue-drained")
        self.assertEqual(wakes(BACK_IMAGE + drained, proxy=False), [])
        self.assertEqual(wakes(BACK_IMAGE + WAKE + drained * 2, proxy=False), [{"line": 3, "drainedLine": 4}])
        for gap in (drained.replace("7a03", "7b03"), drained.rstrip() + " x=123\n", STOP, "pc=ab exit[1] 0 -> 0\n"):
            self.assertEqual(wakes(BACK_IMAGE + WAKE + gap + drained, proxy=False), [{"line": 3}])
        self.assertEqual(wakes(BACK_IMAGE + WAKE * 2 + drained, proxy=False),
                         [{"line": 3}, {"line": 4, "drainedLine": 5}])
        self.assertNotIn("drainedLine", wakes(BACK_IMAGE + WAKE * 17 + drained, proxy=False)[-1])

    def test_backlight_reads_require_one_live_compositor_service(self):
        def read(size, key, plane):
            return (MSG + f"200000003 {size:x}00001513 1b0300000f03 b4900000000 1b0300000000 48 0 "
                    f"backlight-rpc=2889 property={key} mig=2889 ndr=1 arg0=0 arg1={plane} kr=0 -> 0\n")

        def observed(lines, image=PROXY_IMAGE + BACK_IMAGE):
            worker = self.folder / "45.stderr.log"
            worker.write_text(image + lines, encoding="utf-8")
            result = phase5a.inspect_worker(worker, 45, BACK, True)
            return result.get("milestones", {}).get("backlightReads", {})

        params = read(92, "IODisplayParameters", 1)
        calibration = read(116, "backlight-calibration-parameters", 10)
        curve = read(108, "backlight-marketing-table", 10)
        full = params + calibration + curve
        self.assertEqual(observed(full + params), {"parametersLine": 5, "calibrationLine": 6, "curveLine": 7})
        for invalid in (calibration.replace("f03", "e03"), calibration.replace("740000", "700000"),
                        calibration.replace("kr=0", "kr=-536870160"), calibration.replace("b49", "b48"),
                        calibration.replace("-> 0", "-> waiting thread=1"), STOP + calibration,
                        "pc=ab exit[1] 0 -> 0\n" + calibration, ""):
            self.assertEqual(observed(params + invalid + curve), {"parametersLine": 5})
        self.assertFalse(observed(calibration + curve))
        self.assertFalse(observed(full, PROXY_IMAGE + BACK_IMAGE.replace("uid=501", "uid=0")))
        self.assertFalse(observed(full, PROXY_IMAGE + BACK_IMAGE.replace("f 2d ", "f 2e ")))

    def test_window_contacts_require_registration_and_are_independent_of_wakes(self):
        worker = self.folder / "45.stderr.log"

        def read(events, window=True):
            worker.write_text(WINDOW_IMAGE + HID_MATCH + HID_OPEN + HID_MAP + events, encoding="utf-8")
            return phase5a.inspect_worker(worker, 45, BACK, True, window=window).get("milestones", {})

        sample = "window-hid contact phase=2 interval-ms=10 lag-ms=23\n"
        trace = HID_NOTIFY + WAKE + sample * 2 + WAKE.replace("wake", "drained")
        report = read(trace)
        self.assertEqual(report["windowHidContacts"],
                         [{"line": n, "phase": 2, "intervalMs": 10, "lagMs": 23} for n in (11, 12)])
        self.assertEqual(report["windowHidQueueWake"], [{"line": 10, "drainedLine": 13}])
        self.assertNotIn("windowHidContacts", read(trace, window=False))
        for invalid in (sample + HID_NOTIFY, HID_NOTIFY + STOP + sample, HID_NOTIFY + sample.rstrip() + " x=1\n",
                        HID_NOTIFY + sample.replace("phase=2", "phase=0"), HID_NOTIFY + sample.replace("23", "3"*16)):
            self.assertNotIn("windowHidContacts", read(invalid))
        self.assertEqual(len(read(HID_NOTIFY + sample * 70)["windowHidContacts"]), 64)

    def test_window_hid_setup_keeps_one_authenticated_connection(self):
        def setup(suffix, image=WINDOW_IMAGE, window=True):
            worker = self.folder / "45.stderr.log"
            worker.write_text(image + suffix, encoding="utf-8")
            result = phase5a.inspect_worker(worker, 45, BACK, True, window=window)
            return result.get("milestones", {}).get("windowHidSetup", {})

        opened = HID_MATCH + HID_OPEN
        mapped = opened + HID_MAP
        full = mapped + HID_NOTIFY
        lines = {"deviceLine": 4, "match2884Line": 6, "open2862Line": 7}
        self.assertEqual(setup(full), {**lines, "map2863Line": 8, "queueRegistered2867Line": 9})
        self.assertFalse(setup(full, window=False))
        for image in (WINDOW_IMAGE.replace("hid pid=45", "hid pid=46"),
                      WINDOW_IMAGE.replace("57 device", "58 device"), WINDOW_IMAGE.replace("enabled=1", "enabled=0"),
                      WINDOW_IMAGE.replace(DEVICE, DEVICE * 2), WINDOW_IMAGE.replace("device=1403", "device=1503"),
                      WINDOW_IMAGE.replace("uid=501", "uid=0"), WINDOW_IMAGE.replace("f 2d ", "f 2e "),
                      PROXY_IMAGE + DEVICE + BACK_IMAGE, PROXY_IMAGE + BACK_IMAGE + DEVICE):
            self.assertFalse(setup(full, image))
        clear = HID_NOTIFY.replace("ndr=3", "ndr=0")
        # The original failing plugin clears its notify port even after a failed map.
        self.assertEqual(setup(opened + HID_MAP.replace("kr=0", "kr=-536870201") + clear), lines)
        for tail in (clear, clear + HID_NOTIFY, STOP + HID_NOTIFY, "pc=ab exit[1] 0 -> 0\n" + HID_NOTIFY,
                     HID_NOTIFY.replace("4603", "4703"), HID_NOTIFY.replace("kr=0", "kr=17"),
                     HID_NOTIFY.replace("b33", "b32"), HID_NOTIFY.replace("3c80", "4080"),
                     HID_NOTIFY.replace("-> 0", "-> waiting thread=1")):
            self.assertEqual(setup(mapped + tail), {**lines, "map2863Line": 8})
        for bad in (HID_OPEN + HID_MATCH + HID_MAP + HID_NOTIFY, full.replace("00001403", "00001503"),
                    mapped + HID_OPEN.replace("4603", "4703") + HID_NOTIFY.replace("4603", "4703")):
            self.assertNotIn("queueRegistered2867Line", setup(bad))
        self.assertEqual(setup(mapped + HID_OPEN.replace("4603", "4703") + HID_NOTIFY),
                         {**lines, "map2863Line": 8, "queueRegistered2867Line": 10})

    def test_side_button_and_touch_have_independent_notification_streams(self):
        power = DEVICE.replace("window-hid", "window-power").replace("1403", "1503")
        header = WINDOW_IMAGE.replace(DEVICE, DEVICE + power)
        opening = (HID_OPEN + HID_MAP + HID_NOTIFY).replace("1403", "1503").replace("4603", "4703")
        wake = WAKE.replace("window-hid", "window-power").replace("7a03", "7b03")
        off = (MSG + "200000003 5c00001513 b5030000a803 b3100000000 b50300000000 10bc 0 "
               "panel-method=12 in=0 out=0/0 panel-power=0 mig=2865 ndr=1 arg0=12 arg1=1 kr=0 -> 0\n")
        on = off.replace("power=0", "power=1")

        def events(data, window=True):
            worker = self.folder / "45.stderr.log"
            worker.write_text(data, encoding="utf-8")
            return phase5a.inspect_worker(worker, 45, BACK, True, window=window).get("milestones", {})

        rows = events(header + opening + off + WAKE + wake + WAKE.replace("wake", "drained") +
                      wake.replace("wake", "drained") + on + STOP + wake)
        self.assertEqual(rows["windowPowerSetup"], {"deviceLine": 5, "open2862Line": 7,
                                                    "map2863Line": 8, "queueRegistered2867Line": 9})
        self.assertNotIn("windowHidSetup", rows)
        self.assertEqual(rows["windowHidQueueWake"], [{"line": 11, "drainedLine": 13}])
        self.assertEqual(rows["windowPowerQueueWake"], [{"line": 12, "drainedLine": 14}])
        self.assertEqual(rows["panelPower"], [{"line": 10, "powered": False}, {"line": 15, "powered": True}])
        for bad in (header.replace(power, ""), header.replace(power, power * 2),
                    header.replace("1503", "1403"), header.replace("power pid=45", "power pid=46"),
                    header.replace("57 device=1503", "58 device=1503")):
            self.assertNotIn("windowPowerSetup", events(bad + opening))
        self.assertNotIn("windowPowerSetup", events(header + opening, False))
        self.assertNotIn("windowPowerQueueWake", events(header + opening.replace("4703", "4803", 1) + wake))
        self.assertNotIn("panelPower", events(header + opening + on.replace("kr=0", "kr=4")))

    def test_panel_and_timeout_keep_boot_diagnostics_separate(self):
        code, report = self.run_collector("--display", "1x1@2", panel=True, timeout=True)
        self.assertFalse(report["window"])
        self.assertEqual(code, 1)
        self.assertTrue(report["timedOut"] and report["targetImagesVerified"])
        self.assertEqual(report["panelOutput"], {
            "path": "panel.bmp", "verified": True, "pid": 45, "version": 57, "token": 1, "surface": 42,
            "width": 2, "height": 2, "sequence": 1, "startupLine": len(STARTUP.splitlines()) + 1,
            "worker": "workers/45.stderr.log", "workerLine": 5, "sha256": sha256(BITMAP).hexdigest(),
            "nonUniformRGB": True,
        })
        for key in ("firstFrame", "homeScreen", "interaction", "phase5A", "serviceReadiness"):
            self.assertEqual(report[key], "unverified")
        self.assertEqual(phase5a.panel_dimensions("393x852@3"), (1179, 2556))
        self.assertEqual(phase5a.panel_dimensions("1.5x2.5"), (2, 3))

    def test_panel_rejects_unverified_provenance_and_bad_bitmaps(self):
        workers = self.folder / "workers"
        workers.mkdir()
        (workers / "15.stderr.log").write_text(SPRING_IMAGE + SCANOUT, encoding="utf-8")
        panel = self.folder / "panel.bmp"
        recorded = PROXY_IMAGE + BACK_IMAGE + SCANOUT

        def inspect(marker=PANEL, worker=recorded, display="2x2"):
            (self.folder / "startup.stderr.log").write_text(STARTUP + marker, encoding="utf-8")
            (workers / "45.stderr.log").write_text(worker, encoding="utf-8")
            return phase5a.inspect_boot(self.folder, [UUID], display)["panelOutput"]

        panel.write_bytes(BITMAP)
        self.assertTrue(inspect()["verified"])
        self.assertFalse(inspect(display="1x2")["verified"])
        for marker in ("", "guest " + PANEL, PANEL * 2, PANEL.replace("45", "15"), PANEL.replace("57", "58"),
                       PANEL.replace("token=1", "token=0"), PANEL.replace("surface=42", "surface=4294967296"),
                       PANEL.replace("size=2x2", "size=3x2"), PANEL.replace("sequence=1", "sequence=0x1")):
            with self.subTest(marker=marker):
                self.assertFalse(inspect(marker, recorded.replace(SCANOUT, marker.replace("system-panel", "system-scanout")))["verified"])
        for worker in (PROXY_IMAGE + BACK_IMAGE, recorded + SCANOUT, PROXY_IMAGE + SCANOUT + BACK_IMAGE,
                       recorded.replace("version=57 platform=1", "version=57 platform=0"),
                       recorded.replace(SCANOUT, STOP + SCANOUT), recorded.replace(SCANOUT, "guest " + SCANOUT),
                       recorded.replace(SCANOUT, image(45, "/other", 58) + SCANOUT),
                       recorded.replace("sequence=1", "sequence=2"), recorded.replace("surface=42", "surface=43")):
            with self.subTest(worker=worker):
                self.assertFalse(inspect(worker=worker)["verified"])
        panel.unlink()
        self.assertFalse(inspect()["verified"])
        for offset in (0, 2, 6, 10, 14, 18, 22, 26, 28, 30, 34):
            with self.subTest(offset=offset):
                bad = bytearray(BITMAP)
                bad[offset] ^= 1
                panel.write_bytes(bad)
                self.assertFalse(inspect()["verified"])
        for pixels in (BITMAP[:-1], BITMAP + b"x", BITMAP[:54] + bytes(16),
                       BITMAP[:54] + b"\x12\x34\x56\xff" * 3 + b"\x12\x34\x56\x00"):
            panel.write_bytes(pixels)
            self.assertFalse(inspect()["verified"])

    def test_idle_exit_diagnostics(self):
        _, report = self.run_collector("--idle-exit")
        self.assertEqual(report["serviceProfile"], "full")
        self.assertTrue(report["idleExitRequested"])
        self.assertFalse(report["idleExitEnabled"])
        with (self.evidence / "startup.stderr.log").open("a", encoding="utf-8") as log:
            log.write("\nidle-exit-policy enabled=1\nidle-exit-request pid=44 live=101 clean_ms=240001\n"
                      "idle-exit-reaped pid=44 status=9\n"
                      "service-policy enabled=1\nservice-policy activations=24C69\n"
                      "service-registration ready\n"
                      "service-registration applied definitions=523 removed=163 deletions=638 device-tree=1 seymour=1\n"
                      "service-policy unresolved=com.apple.client\n"
                      "service-policy unresolved=com.apple.client\n"
                      "service-policy demand=com.apple.liveactivitiesd\n"
                      "service-policy label=com.apple.pfd removed=1 deferred=0\n"
                      "service-policy label=com.apple.other removed=0 deferred=8\n"
                      "com.apple.xpc.launchd|boot (user/501/com.apple.spaceattributiond) <Error>: "
                      "Could not import service from caller: path = /jobs/storage.plist, "
                      "caller = launchd[1], error = 138: Service cannot be loaded on this hardware\n"
                      "Ignoring disabled state because DisableAllowed=false: com.apple.DumpPanic\n")
        checked = phase5a.inspect_boot(self.evidence, [UUID])
        self.assertTrue(checked["servicePolicyEnabled"])
        self.assertEqual(checked["servicePolicyActivations"], "24C69")
        self.assertEqual(checked["serviceRegistration"], {
            "status": "applied", "definitions": 523, "removed": 163, "deletions": 638, "deviceTree": 1, "seymour": 1})
        self.assertEqual(checked["servicePolicyUnresolved"], {"com.apple.client": 2})
        self.assertEqual(checked["servicePolicyDemand"], {"com.apple.liveactivitiesd": 1})
        self.assertEqual(checked["servicePolicyRemoved"], {"com.apple.pfd": 1})
        self.assertEqual(checked["servicePolicyDeferred"], {"com.apple.other": 1})
        self.assertEqual(list(checked["hardwareRejectedServices"]), ["com.apple.spaceattributiond"])
        self.assertTrue(checked["idleExitEnabled"])
        self.assertEqual(checked["idleExitRequests"], 1)
        self.assertEqual(checked["idleExitReaps"][0]["pid"], 44)
        self.assertEqual(checked["ignoredServiceOverrides"], ["com.apple.DumpPanic"])

    def test_idroid_defaults_to_home_without_diagnostic_overrides(self):
        config = self.root / "System/Library/xpc/launchd.plist"
        config.parent.mkdir(parents=True)
        config.write_bytes(plistlib.dumps({"LaunchDaemons": {
            "pfd": {"Label": "com.apple.pfd", "Program": "/usr/libexec/pfd"},
        }}))
        version = self.root / "System/Library/CoreServices/SystemVersion.plist"
        version.parent.mkdir(parents=True, exist_ok=True)
        version.write_bytes(plistlib.dumps({"ProductBuildVersion": "24C69"}))
        code, report = self.run_collector(default_profile=True)
        self.assertEqual(code, 0)
        self.assertEqual(report["gpuMode"], "full")
        self.assertNotIn("--gpu-mode", report["command"])
        self.assertEqual(report["posterCache"], {"policy": "empty", "moved": [], "warnings": []})
        self.assertEqual(report["bootMode"], "skip-setup")
        self.assertTrue(report["preparedSkipSetup"] and report["preparedIdroidHome"])
        self.assertTrue(report["preparedBGRA8"])
        self.assertFalse(report["preparedHomePrefs"])
        data = self.evidence / "var"
        prefs = data / "mobile/Library/Preferences"
        buddy = plistlib.loads((prefs / "com.apple.purplebuddy.plist").read_bytes())
        for key in ("SetupDone", "SetupFinishedAllSteps", "ForceNoBuddy",
                    "HSA2UpgradeMiniBuddy3Ran", "PaymentMiniBuddy4Ran"):
            self.assertIs(buddy[key], True)
        self.assertEqual((buddy["Language"], buddy["Locale"]), ("en-US", "en_US"))
        self.assertEqual(buddy["setupMigratorVersion"], 13)
        migration = plistlib.loads((prefs / "com.apple.migration.plist").read_bytes())
        self.assertEqual(migration["LastSystemVersion"], "24C69")
        springboard = data / "Managed Preferences/mobile/com.apple.springboard.plist"
        self.assertEqual(plistlib.loads(springboard.read_bytes()),
                         {"SBDontLockEver": True, "SBDisableHomeButtonDoublePress": True})
        icons = data / "preferences/FeatureFlags/Domain/IconServices.plist"
        self.assertEqual(plistlib.loads(icons.read_bytes()), {"EnhancedGlass": {"Enabled": False}})
        direct = self.folder / "daily"
        idroid_services.prepare_session(self.root, direct, self.folder / "daily.tsv")
        self.assertEqual((self.folder / "daily.tsv").read_bytes(),
                         (self.evidence / "idroid-services.tsv").read_bytes())
        self.assertTrue(report["preparedPersona"])
        self.assertEqual(report["serviceRegistration"], {"status": "unobserved"})
        self.assertEqual(report["idroidVolumeMode"], "skip-setup")
        self.assertEqual(report["idroidSetupFlags"], {
            "SetupDone": True, "SetupFinishedAllSteps": True, "ForceNoBuddy": True})
        self.assertEqual(plistlib.loads((data / "keybags/persona.kb").read_bytes()), {
            "UsePersonaManifestVersion": 1, "UsePersonaGenerationID": 1, "UserPersonaDictionary": {},
        })
        for path in ("containers/Bundle/Application", "containers/Shared/SystemGroup",
                     "db/timezone", "run/lockdown", "logs/CrashReporter", "installd/Library/Caches"):
            self.assertTrue((data / path).is_dir() and (direct / path).is_dir())
        def manifest(volume):
            return {p.relative_to(volume): p.read_bytes() for p in volume.rglob("*") if p.is_file()}
        self.assertEqual(manifest(data), manifest(direct))

    def test_idroid_explicit_manual_and_reuse_preserve_setup_and_signed_registry(self):
        config = self.root / "System/Library/xpc/launchd.plist"
        config.parent.mkdir(parents=True)
        raw = plistlib.dumps({"LaunchDaemons": {
            name: {"Label": "com.apple." + name, "Program": "/usr/libexec/" + name}
            for name in ("pfd", "wifip2pd", "lsd", "notifyd", "SpringBoard", "purplebuddy.budd", "other")
        }}, fmt=plistlib.FMT_BINARY)
        config.write_bytes(raw)
        code, report = self.run_collector("--boot-mode", "manual", default_profile=True)
        self.assertEqual(code, 0)
        self.assertEqual(report["serviceProfile"], "idroid")
        self.assertFalse(report["preparedSkipSetup"] or report["preparedHomePrefs"])
        self.assertFalse(report["preparedIdroidHome"])
        self.assertEqual(report["idroidVolumeMode"], "manual")
        self.assertEqual(set(report["disabledJobs"]), {"com.apple.pfd", "com.apple.wifip2pd"})
        data = self.evidence / "var"
        self.assertTrue(report["preparedBGRA8"])
        display = data / "Managed Preferences/mobile/.GlobalPreferences.plist"
        self.assertEqual(plistlib.loads(display.read_bytes()), {
            "CAEnableDeepFramebuffer": False, "com.apple.arkit.planeEstimation.mlOnANEDevices": False})
        overrides = data / "db/com.apple.xpc.launchd/disabled.plist"
        original = overrides.read_bytes()
        self.assertEqual(plistlib.loads(original), dict.fromkeys(idroid_services.DISABLED, True))
        self.assertTrue(overrides.with_name("disabled.migrated").is_file())
        self.assertEqual(report["servicePlan"]["retainedEntries"], 5)
        self.assertNotIn("pfd", plistlib.loads((self.evidence / "idroid-jobs.plist").read_bytes()))
        self.assertIn("1\tcom.apple.pfd\t/usr/libexec/pfd\n", (self.evidence / "idroid-services.tsv").read_text())
        self.assertEqual(phase5a.configure_services(self.root, data, "idroid", True), report["disabledJobs"])
        with self.assertRaises(ValueError):
            phase5a.configure_services(self.root, data, "full", True)
        self.assertEqual(overrides.read_bytes(), original)
        # A historical iDroid volume may predate the display preference.
        # The measurement-only reuse path must not migrate it.
        old = plistlib.dumps({"custom": "keep"})
        display.write_bytes(old)
        pc = phase5a.poster_cache
        cache = data / pc.EXTENSIONS / pc.MERCURY / "configurations/id/versions/0/scratch/SnapshotCache.cachedb"
        image = cache / pc.BUNDLES / "test" / pc.COMPOSITE
        image.parent.mkdir(parents=True)
        image.write_bytes(b"AAPL")
        self.evidence = self.folder / "idroid-reuse"
        self.args[-1] = str(self.evidence)
        code, reused = self.run_collector("--boot-mode", "reuse-data", "--data-dir", str(data),
                                          "--gpu-mode", "apps", default_profile=True)
        self.assertEqual(code, 0)
        self.assertEqual(reused["command"][reused["command"].index("--gpu-mode") + 1], "apps")
        self.assertEqual(reused["posterCache"]["policy"], "before-png")
        self.assertEqual(len(reused["posterCache"]["moved"]), 1)
        self.assertTrue(cache.with_name("SnapshotCache.before-png").is_dir())
        self.assertFalse(cache.exists())
        self.assertFalse(reused["preparedBGRA8"])
        self.assertFalse(reused["preparedIdroidHome"])
        self.assertEqual(reused["idroidVolumeMode"], "manual")
        self.assertEqual(reused["idroidSetupFlags"], {})
        self.assertFalse((data / "mobile/Library/Preferences/com.apple.purplebuddy.plist").exists())
        self.assertFalse((data / "Managed Preferences/mobile/com.apple.springboard.plist").exists())
        self.assertEqual(display.read_bytes(), old)
        idroid_services.prepare_session(self.root, data, self.folder / "manual-daily.tsv")
        self.assertFalse((data / "mobile/Library/Preferences/com.apple.purplebuddy.plist").exists())
        self.assertFalse((data / "Managed Preferences/mobile/com.apple.springboard.plist").exists())
        (data / idroid_services.BOOT_MODE).write_text("unknown", encoding="ascii")
        with self.assertRaisesRegex(ValueError, "boot mode marker"):
            idroid_services.prepare_session(self.root, data, self.folder / "invalid.tsv")
        overrides.write_bytes(plistlib.dumps({}))
        with self.assertRaises(ValueError):
            phase5a.configure_services(self.root, data, "idroid", True)
        self.assertEqual(config.read_bytes(), raw)

    def test_idroid_removable_apps_only_on_new_skip_volume(self):
        version = self.root / "System/Library/CoreServices/SystemVersion.plist"
        version.parent.mkdir(parents=True, exist_ok=True)
        version.write_bytes(plistlib.dumps({"ProductBuildVersion": "24C69"}))
        app = self.root / "private/var/staged_system_apps/MobileNotes.app"
        (app / "_CodeSignature").mkdir(parents=True)
        (app / "_CodeSignature/CodeResources").write_bytes(b"resources")
        (app / "Assets.car").write_bytes(b"icons")
        identifier = "com.apple.mobilenotes"
        (app / "Info.plist").write_bytes(plistlib.dumps(dict(CFBundleIdentifier=identifier,
                                                             CFBundleExecutable="MobileNotes")))
        (app / "MobileNotes").write_bytes(b"fixture")
        (app.parent / "EmojiPoster.app").mkdir()
        data = self.folder / "new"
        bundles = data / "containers/Bundle/Application"
        idroid_services.seed_data_volume(data)
        (data / "iUWP").mkdir()
        with self.assertRaises(ValueError):
            idroid_services.stage_system_apps(self.root, data)
        self.assertEqual(list(bundles.iterdir()), [])
        with patch.dict(idroid_services.STAGED_APPS, MobileNotes=(identifier, sha256(b"fixture").hexdigest())):
            self.assertEqual(phase5a.prepare_idroid_data(self.root, data, "skip-setup")[2], [identifier])
            container, = bundles.iterdir()
            meta = plistlib.loads((container / ".com.apple.mobile_container_manager.metadata.plist").read_bytes())
            self.assertEqual(meta["MCMMetadataIdentifier"], identifier)
            self.assertEqual(meta["MCMMetadataUUID"], container.name)
            self.assertEqual(meta["MCMMetadataContentClass"], 1)
            installed = container / app.name / "MobileNotes"
            self.assertEqual(installed.read_bytes(), b"fixture")
            installed.unlink()
            self.assertEqual(phase5a.prepare_idroid_data(self.root, data, "skip-setup", reuse=True)[2], [])
            self.assertFalse(installed.exists())
            self.assertEqual((app / "MobileNotes").read_bytes(), b"fixture")
            manual = self.folder / "manual"
            (manual / "iUWP").mkdir(parents=True)
            self.assertEqual(phase5a.prepare_idroid_data(self.root, manual, "manual")[2], [])

    def test_external_widget_schema_is_registered_once(self):
        data = self.folder / "widget-data"
        provider = self.root / "System/Library/PrivateFrameworks/CalendarWidget.framework/PlugIns/IntentsExtension.appex"
        widget = Path("MobileCal.app/PlugIns/CalendarWidgetExtension.appex")
        source = self.root / "private/var/staged_system_apps" / widget
        relative = Path("Base.lproj/CalendarWidgetIntents.intentdefinition")
        (provider / relative.parent).mkdir(parents=True)
        source.mkdir(parents=True)
        schema = plistlib.dumps({"INIntents": [{"INIntentName": "Example"}]})
        (provider / relative).write_bytes(schema)
        (provider / "Info.plist").write_bytes(plistlib.dumps({
            "CFBundleIdentifier": "test.provider",
            "NSExtension": {"NSExtensionPointIdentifier": "com.apple.intents-service"}}))
        info = plistlib.dumps({"INIntentsExtensionBundleIdentifier": "test.provider",
                               "NSExtension": {"NSExtensionPointIdentifier": "com.apple.widgetkit-extension",
                                               "NSExtensionAttributes": {"IntentsSupported": ["ExampleIntent"]}}})
        (source / "Info.plist").write_bytes(info)
        uid = "11111111-1111-1111-1111-111111111111"
        app = data / "containers/Bundle/Application" / uid
        daemon = data / "mobile/Containers/Data/InternalDaemon" / uid
        cache = daemon / "Library/Caches"
        cache.mkdir(parents=True)
        (app / widget).mkdir(parents=True)
        for container, owner, kind in ((app, "com.apple.mobilecal", 1), (daemon, "com.apple.lsd", 10)):
            (container / ".com.apple.mobile_container_manager.metadata.plist").write_bytes(
                plistlib.dumps({"MCMMetadataIdentifier": owner, "MCMMetadataContentClass": kind}))
        index = cache / "com.apple.LaunchServices-123-v2.csstore"
        system = cache / ("SystemDataOnly-" + index.name)
        index.write_bytes(b"old")
        system.write_bytes(b"system")
        installed = app / widget
        (installed / "Info.plist").write_bytes(b"other version")
        idroid_services.stage_widget_intents(self.root, data)
        self.assertTrue(index.exists())
        self.assertFalse((installed / relative).exists())
        (installed / "Info.plist").write_bytes(info)
        idroid_services.stage_widget_intents(self.root, data)
        self.assertEqual((installed / relative).read_bytes(), schema)
        self.assertFalse((source / relative).exists())
        self.assertFalse(index.exists())
        self.assertEqual(next(cache.glob("*.bak")).read_bytes(), b"old")
        self.assertEqual(system.read_bytes(), b"system")
        index.write_bytes(b"rebuilt")
        (installed / relative).write_bytes(b"existing")
        idroid_services.stage_widget_intents(self.root, data)
        self.assertEqual((installed / relative).read_bytes(), b"existing")
        self.assertEqual(index.read_bytes(), b"rebuilt")

    def test_idroid_direct_preparation_isolated_and_repeatable(self):
        version = self.root / "System/Library/CoreServices/SystemVersion.plist"
        version.parent.mkdir(parents=True, exist_ok=True)
        version.write_bytes(plistlib.dumps({"ProductBuildVersion": "24C69"}))
        config = self.root / "System/Library/xpc/launchd.plist"
        config.parent.mkdir(parents=True)
        config.write_bytes(plistlib.dumps(dict(LaunchDaemons={
            "pfd": dict(Label="com.apple.pfd", Program="/usr/libexec/pfd"),
            "time": dict(Label="com.apple.mobiletimerd", Program="/usr/libexec/mobiletimerd",
                         RunAtLoad=True, KeepAlive=True, LaunchEvents={"timer": {}})})))
        prepare = idroid_services.prepare_session
        data = self.folder / "data"
        policy = self.folder / "policy.tsv"
        with self.assertRaises(ValueError):
            prepare(self.root, self.root / "unsafe", policy)
        with self.assertRaises(ValueError):
            prepare(self.root, data, self.root / "unsafe.tsv")
        data.mkdir()
        other = data / "original"
        other.write_bytes(b"present")
        with self.assertRaises(ValueError):
            prepare(self.root, data, policy)
        self.assertEqual(list(data.iterdir()), [other])
        data = self.folder / "separate"
        prepare(self.root, data, policy)
        self.assertIn("12\tcom.apple.mobiletimerd\t", policy.read_text())
        display = data / "Managed Preferences/mobile/.GlobalPreferences.plist"
        self.assertEqual(plistlib.loads(display.read_bytes()), {
            "CAEnableDeepFramebuffer": False, "com.apple.arkit.planeEstimation.mlOnANEDevices": False})
        animation = display.with_name("com.apple.coreanimation.plist")
        self.assertEqual(plistlib.loads(animation.read_bytes()), {"CAEnableMedina": False})
        animation.write_bytes(plistlib.dumps({"CAEnableMedina": True, "custom": 7}))
        persona = data / "keybags/persona.kb"
        existing = plistlib.dumps({"UsePersonaGenerationID": 9, "UserPersonaDictionary": {"existing": True}})
        persona.write_bytes(existing)
        display.write_bytes(plistlib.dumps({"custom": "value"}))
        buddy = data / "mobile/Library/Preferences/com.apple.purplebuddy.plist"
        buddy.write_bytes(plistlib.dumps({"SetupDone": False, "Language": "zh-Hans", "Locale": "zh_CN"}))
        springboard = data / "Managed Preferences/mobile/com.apple.springboard.plist"
        springboard.write_bytes(plistlib.dumps({"custom": "keep", "SBDisallowGlassTime": True,
                                               "SBAlwaysRenderSystemApertureFillOnGPU": True}))
        migration = buddy.with_name("com.apple.migration.plist")
        previous = plistlib.dumps({"LastSystemVersion": "prior"})
        migration.write_bytes(previous)
        db = data / "db/com.apple.xpc.launchd/disabled.plist"
        before = plistlib.loads(db.read_bytes())
        db.write_bytes(plistlib.dumps({**before, "com.apple.pfd": False, "com.apple.cloudd": True, "custom": True}))
        with self.assertRaisesRegex(ValueError, "incomplete"):
            phase5a.configure_services(self.root, data, "idroid", True)
        second = self.folder / "next.tsv"
        prepare(self.root, data, second)
        updated = plistlib.loads(buddy.read_bytes())
        self.assertTrue(updated["SetupDone"] and updated["ForceNoBuddy"])
        self.assertEqual((updated["Language"], updated["Locale"]), ("zh-Hans", "zh_CN"))
        managed = plistlib.loads(springboard.read_bytes())
        self.assertIs(managed["SBDontLockEver"], True)
        self.assertEqual(managed["custom"], "keep")
        self.assertNotIn("SBDisallowGlassTime", managed)
        self.assertNotIn("SBAlwaysRenderSystemApertureFillOnGPU", managed)
        self.assertEqual(persona.read_bytes(), existing)
        self.assertEqual(plistlib.loads(animation.read_bytes()), {"CAEnableMedina": False, "custom": 7})
        self.assertEqual(migration.read_bytes(), previous)
        self.assertEqual(plistlib.loads(display.read_bytes()), {
            "custom": "value", "CAEnableDeepFramebuffer": False,
            "com.apple.arkit.planeEstimation.mlOnANEDevices": False})
        self.assertTrue(display.read_bytes().startswith(b"<?xml"))
        self.assertEqual(policy.read_bytes(), second.read_bytes())
        self.assertEqual(plistlib.loads(db.read_bytes()), {**before, "custom": True})
        db.unlink()
        db.with_name("disabled.migrated").unlink()
        (data / idroid_services.BOOT_MODE).unlink()
        self.assertIsNone(idroid_services.volume_mode(data))
        prepare(self.root, data, self.folder / "legacy.tsv")
        self.assertEqual(plistlib.loads(db.read_bytes()), before)
        self.assertTrue(db.read_bytes().startswith(b"<?xml"))
        self.assertTrue(db.with_name("disabled.migrated").is_file())
        self.assertTrue(phase5a.idroid_setup_flags(data)["ForceNoBuddy"])
        (data / "iUWP/ios-service-profile").write_bytes(b"other")
        with self.assertRaises(ValueError):
            prepare(self.root, data, self.folder / "reject.tsv")

    def test_idroid_display_preserves_existing_choice_and_rejects_invalid_data(self):
        data = self.folder / "old-volume"
        display = data / "Managed Preferences/mobile/.GlobalPreferences.plist"
        display.parent.mkdir(parents=True)
        original = plistlib.dumps({"CAEnableDeepFramebuffer": True, "custom": 1,
                                  "com.apple.arkit.planeEstimation.mlOnANEDevices": True}, fmt=plistlib.FMT_BINARY)
        display.write_bytes(original)
        icons = data / "preferences/FeatureFlags/Domain/IconServices.plist"
        icons.parent.mkdir(parents=True)
        custom = plistlib.dumps({"EnhancedGlass": {"Enabled": True}, "unrelated": 1})
        icons.write_bytes(custom)
        self.assertTrue(idroid_services.seed_display_preferences(data))
        self.assertFalse(idroid_services.seed_display_preferences(data))
        self.assertEqual(display.read_bytes(), original)
        self.assertEqual(icons.read_bytes(), custom)
        original = plistlib.dumps(["bad"])
        display.write_bytes(original)
        with self.assertRaises(ValueError):
            idroid_services.seed_display_preferences(data)
        self.assertEqual(display.read_bytes(), original)

    def test_idroid_home_requires_build_unless_already_migrated(self):
        data = self.folder / "data"
        data.mkdir()
        with self.assertRaisesRegex(ValueError, "ProductBuildVersion"):
            phase5a.seed_idroid_home(self.root, data)
        self.assertEqual(list(data.iterdir()), [])
        migration = data / "mobile/Library/Preferences/com.apple.migration.plist"
        migration.parent.mkdir(parents=True)
        migration.write_bytes(plistlib.dumps({"LastSystemVersion": "previous"}))
        phase5a.seed_idroid_home(self.root, data)
        self.assertEqual(plistlib.loads(migration.read_bytes()), {"LastSystemVersion": "previous"})

    def test_idroid_iphone_launch_rules(self):
        self.assertEqual(len(idroid_services.DISABLED), 163)
        self.assertEqual(len(idroid_services.RULES["core"]), 40)
        self.assertFalse(idroid_services.DISABLED & idroid_services.PRESERVE)
        common = dict(RunAtLoad=True, KeepAlive={"SuccessfulExit": False}, LaunchEvents={"x": {}},
                      MachServices={"com.apple.aps.seymour": True, "other": True}, _LimitLoadToDeviceTree="a")
        jobs = {label: dict(common, Label="com.apple." + label) for label in
                ("pfd", "analyticsd", "lsd", "chronod", "remindd", "mobiletimerd", "fitcore",
                 "spaceattributiond", "cloudd", "weatherd", "osanalytics.osanalyticshelper")}
        jobs["cryptex"] = dict(Label="demo", ProgramArguments=["/System/Cryptexes/App/foo"])
        jobs["invalid"] = "untouched"
        jobs["analyticsd"]["DisableAllowed"] = False
        config = self.root / "System/Library/xpc/launchd.plist"
        config.parent.mkdir(parents=True)
        manifest = {f"/System/Library/LaunchDaemons/com.apple.{name}.plist": job for name, job in jobs.items()}
        manifest["/System/Library/LaunchDaemons/com.apple.pfd-alt.plist"] = jobs["pfd"]
        config.write_bytes(plistlib.dumps({"LaunchDaemons": manifest}))
        summary = idroid_services.compile_plan(self.root, self.folder)
        self.assertTrue(summary["registrationPlan"]["encoded"])
        self.assertEqual(summary["registrationPlan"]["deviceTree"], 1)
        self.assertEqual(summary["registrationPlan"]["seymour"], 1)
        tsv = (self.folder / "idroid-services.tsv").read_text()
        self.assertTrue(tsv.startswith("iNT-iPhone-2\n"))
        rules = tsv.split("@registration\t")[1].splitlines()
        self.assertEqual(int(rules[0]), len(rules) - 1)
        self.assertEqual(sum("\tcom.apple.pfd\t" in row for row in rules), 2)
        self.assertIn("30\tcom.apple.spaceattributiond\t/System/Library/LaunchDaemons/com.apple.spaceattributiond.plist", rules)
        self.assertIn("46\tcom.apple.fitcore\t/System/Library/LaunchDaemons/com.apple.fitcore.plist", rules)
        self.assertFalse(any("\tcom.apple.lsd\t" in row for row in rules))
        plan = idroid_services.prune_jobs(jobs, False)
        self.assertNotIn("pfd", plan)
        self.assertNotIn("analyticsd", plan)
        self.assertNotIn("cryptex", plan)
        self.assertIn("cryptex", idroid_services.prune_jobs(jobs, True))
        self.assertEqual(plan["invalid"], "untouched")
        for keep in ("lsd", "chronod"):
            self.assertEqual(plan[keep], jobs[keep])
        for label in ("remindd", "mobiletimerd", "cloudd", "weatherd", "osanalytics.osanalyticshelper"):
            self.assertEqual("RunAtLoad" in plan[label], label in ("remindd", "mobiletimerd"))
            self.assertNotIn("KeepAlive", plan[label])
            self.assertEqual("LaunchEvents" in plan[label], label in ("weatherd", "osanalytics.osanalyticshelper"))
            self.assertEqual(plan[label]["MachServices"], common["MachServices"])
        self.assertNotIn("_LimitLoadToDeviceTree", plan["spaceattributiond"])
        self.assertEqual(plan["fitcore"]["MachServices"], {"other": True})
        self.assertIn("com.apple.aps.seymour", jobs["fitcore"]["MachServices"])
        previous = {"com.apple.cloudd": True, "com.apple.fitcore": True, "com.apple.pfd": False, "other": True}
        self.assertEqual(idroid_services.disabled_database(previous), dict.fromkeys(idroid_services.DISABLED | {"other"}, True))

    def test_configd_override_tracks_extracted_program(self):
        label, program = "com.apple.configd", "/usr/libexec/configd"
        self.assertEqual(phase5a.SERVICES[label], program)
        self.assertNotIn(label, phase5a.TARGETS)
        config = self.root / "System/Library/xpc/launchd.plist"
        config.parent.mkdir(parents=True)
        original = plistlib.dumps({"LaunchDaemons": {
            "/System/Library/LaunchDaemons/com.apple.configd.plist": {
                "Label": label, "ProgramArguments": [program],
                "MachServices": {"com.apple.SystemConfiguration.configd": True}},
        }})
        config.write_bytes(original)
        for present in (False, True):
            with self.subTest(present=present):
                if present:
                    executable = self.root / program.lstrip("/")
                    executable.parent.mkdir(parents=True)
                    executable.touch()
                self.evidence = self.folder / ("present" if present else "missing")
                self.args[-1] = str(self.evidence)
                code, report = self.run_collector("--disable-missing-jobs")
                self.assertEqual(code, 0)
                self.assertEqual(report["disabledJobs"], {} if present else {label: program})
                overrides = self.evidence / "var/db/com.apple.xpc.launchd/disabled.plist"
                self.assertEqual(plistlib.loads(overrides.read_bytes()), {} if present else {label: True})
                self.assertFalse(report["services"][label]["imageVerified"])
                self.assertEqual(config.read_bytes(), original)

    def test_service_volume_rejects_changed_account_seed(self):
        store = self.root / "private/var/db/DarwinDirectory/local/recordStore.data"
        store.parent.mkdir(parents=True)
        store.write_bytes(bytes(43016))
        version = self.root / "System/Library/CoreServices/SystemVersion.plist"
        version.parent.mkdir(parents=True)
        version.write_bytes(plistlib.dumps({"ProductBuildVersion": "other"}))
        self.assertFalse(phase5a.seed_service_data(self.root, self.evidence))
        version.write_bytes(plistlib.dumps({"ProductBuildVersion": "24C69"}))
        with self.assertRaisesRegex(ValueError, "DarwinDirectory seed"):
            phase5a.seed_service_data(self.root, self.evidence)
        self.assertFalse((self.evidence / "db").exists())

    def test_timezone_parents_in_fresh_volume(self):
        version = self.root / "usr/share/zoneinfo.default/+VERSION"
        version.parent.mkdir(parents=True)
        version.write_text("2026b")
        code, report = self.run_collector("--prepare-log-dirs", "--prepare-user-dirs")
        self.assertEqual(code, 0)
        for directory in ("db/timezone/tz", "mobile/tmp"):
            self.assertIn(directory, report["preparedUserDirs"])
            self.assertTrue((self.evidence / "var" / directory).is_dir())
        self.assertFalse((self.root / "var").exists())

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
        self.host.with_name("phase3-sessiond.exe").write_bytes(b"offline session server")
        self.host.with_name("iuwp_phase3.dll").write_bytes(b"offline bridge")
        code, report = self.run_collector("--disable-missing-jobs", "--prepare-log-dirs", "--prepare-user-dirs",
                                          "--display", "390x844@3",
                                          "--timeout-ms", "15000", "--boot-process-limit", "40")
        self.assertEqual(code, 0)
        self.assertTrue(report["targetImagesVerified"])
        self.assertEqual(report["disabledJobs"], {"svc.a": "/missing", "svc.b": "/usr/libexec/absent"})
        self.assertEqual(report["hostSha256"], sha256(b"offline host").hexdigest())
        self.assertEqual(report["bridgeSha256"], sha256(b"offline bridge").hexdigest())
        self.assertEqual(report["sessiondSha256"], sha256(b"offline session server").hexdigest())
        self.assertIn("limitation", report)
        disabled = self.evidence / "var/db/com.apple.xpc.launchd/disabled.plist"
        self.assertEqual(plistlib.loads(disabled.read_bytes()), {"svc.a": True, "svc.b": True})
        self.assertEqual(config.read_bytes(), original)
        self.assertEqual(report["preparedLogDirs"], ["db/diagnostics", "db/uuidtext", "log/com.apple.xpc.launchd", "logs"])
        for directory in report["preparedLogDirs"]:
            self.assertTrue((self.evidence / "var" / directory).is_dir())
        self.assertEqual(report["preparedUserDirs"], [
            "root/Library/Preferences", "mobile/Library/MobileContainerManager",
            "mobile/Library/Caches", "boot", "keybags", "run", "tmp"])
        for directory in report["preparedUserDirs"]:
            self.assertEqual(list((self.evidence / "var" / directory).iterdir()), [])
        self.assertFalse((self.evidence / "var/mobile/Library/Preferences").exists())
        self.assertFalse((self.root / "var").exists())
        self.assertIn("390x844@3", report["command"])
        self.assertFalse(report["panelOutput"]["verified"])
        self.assertIn("error", report["panelOutput"])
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
        self.assertNotIn("sessiondSha256", report)
        self.assertFalse((self.evidence / "var/tmp").exists())
        self.assertFalse((self.evidence / "var/run").exists())
        self.assertFalse((self.evidence / "var/root").exists())
        self.assertEqual(report["preparedLogDirs"], [])
        self.assertEqual(report["preparedUserDirs"], [])
        self.assertFalse((self.evidence / "var/mobile/Library/Caches").exists())
        self.assertFalse((self.evidence / "var/keybags").exists())
        self.assertFalse((self.evidence / "var/db").exists())

    def test_timeout_preserves_checkpoints(self):
        code, report = self.run_collector(timeout=True)
        self.assertEqual(code, 1)
        self.assertTrue(report["timedOut"])
        self.assertIsNone(report["runtimeExitCode"])
        self.assertTrue(report["targetImagesVerified"])

    def test_fresh_data_volume_is_independent(self):
        data = self.folder / "guest"
        with patch.object(subprocess, "run") as run:
            for invalid in (self.folder, self.root / "guest", self.evidence, self.evidence / "var"):
                with self.assertRaises(SystemExit):
                    phase5a.main([*self.args, "--fresh-data-dir", str(invalid)])
            run.assert_not_called()
        self.assertFalse(self.evidence.exists())
        code, report = self.run_collector("--fresh-data-dir", str(data))
        self.assertEqual(code, 0)
        self.assertEqual(report["systemData"], str(data))
        self.assertTrue(data.is_dir())
        self.assertFalse((self.evidence / "var").exists())

    def test_requires_new_directory_outside_firmware(self):
        self.evidence.mkdir()
        with patch.object(subprocess, "run") as run:
            for folder in (self.evidence, self.root / "evidence"):
                with self.assertRaises(SystemExit):
                    phase5a.main([*self.args[:-1], str(folder)])
            run.assert_not_called()
        self.assertFalse((self.root / "evidence").exists())

    def _build_full_session(self, *, extra_startup="", sb_extra="", rbs_extra="", bb_extra="",
                            apps=(), keybag_direct_exit=0, aks_missing=False, sb_aks_kr=0):
        """Construct a multi-service authentic 24C69 session for acceptance tests."""
        workers = self.folder / "workers"
        workers.mkdir(exist_ok=True)
        rbs_path = phase5a.RBS
        kb_path = phase5a.SERVICES["com.apple.mobile.keybagd"]
        paint = PANEL.replace("system-panel", "system-paint")
        startup = STARTUP
        if aks_missing:
            startup += ("pc=23fd8802c write[4] 3 31e768250 60com.apple.xpc.launchd|"
                        "2026-12-21 07:07:34.241871 <Notice>: failed to find AppleKeyStore service\n")
        startup += (
            f"pc=23a posix_spawn[244] 0 path={rbs_path} task=100 pid=10 host-pid=1010 suspended=0 -> 0\n"
            "com.apple.xpc.launchd| (system/com.apple.runningboardd [10]) <Notice>: service spawned with pid 10\n"
        )
        if keybag_direct_exit is not None:
            startup += f"pc=23a posix_spawn[244] 0 path={kb_path} spawn-attr=256 pid=6 host-pid=1006 suspended=1 -> 0\n"
            (workers / "6.stderr.log").write_text(
                image(6, kb_path, 7).replace("=501", "=0") + f"pc=123 exit[1] {keybag_direct_exit:x} -> 0\n",
                encoding="utf-8",
            )
        for app_pid, app_ver, app_task, app_name, app_trace in apps:
            path = f"/Applications/{app_name}.app/{app_name}"
            bundle = phase5a.APP_IDS[app_name]
            startup += (
                f"pc=23fd900f8 posix_spawn[244] 1 2 3 4 5 path={path} spawn-launch=3 "
                f"app-container=matched home=1 system-application-image-category=14 "
                f"ipc=boot-copy port=1c03 task=100 pid={app_pid} host-pid={50000 + app_pid} suspended=0 -> 0\n"
                f"pc=23fd8802c write[4] 3 500501b20 9fcom.apple.xpc.launchd|2026-12-20 17:16:04.947018 "
                f"(user/501/UIKitApplication:{bundle}[6335][rb-legacy] [{app_pid}]) <Notice>: service spawned with pid {app_pid}\n"
            )
            (workers / f"{app_pid}.stderr.log").write_text(
                f"ipc=boot-adopt port=1103 task={app_task}\n" + image(app_pid, path, app_ver) + app_trace,
                encoding="utf-8",
            )
        startup += paint + extra_startup
        (self.folder / "startup.stderr.log").write_text(startup, encoding="utf-8")

        aks_line = (MSG + f"200000003 5000001513 510300000703 af900000000 510300000000 30 0 "
                    f"mig=2809 ndr=1 arg0=0 arg1=37 kr={sb_aks_kr} -> 0\n")
        sb_trace = "ipc=boot-adopt port=1103 task=114\n" + SPRING_IMAGE + aks_line + sb_extra
        (workers / "15.stderr.log").write_text(sb_trace, encoding="utf-8")

        rbs_trace = "ipc=boot-adopt port=1103 task=108\n" + image(10, rbs_path, 23).replace("=501", "=0") + rbs_extra
        (workers / "10.stderr.log").write_text(rbs_trace, encoding="utf-8")

        bb_adopt = "ipc=boot-adopt port=1103 task=111\n"
        bb_header = bb_adopt + PROXY_IMAGE + bb_adopt + BACK_IMAGE.replace("pc=", DEVICE + "pc=")
        bb_trace = bb_header + HID_MATCH + HID_OPEN + HID_MAP + HID_NOTIFY + SCANOUT + bb_extra
        (workers / "45.stderr.log").write_text(bb_trace, encoding="utf-8")
        return phase5a.inspect_boot(self.folder, [UUID], "2x2", window=True)

    @staticmethod
    def _broker_pair(app_pid, app_ver, app_task, *, live=True, rx_port="b703", rbs_port="15103"):
        rbs = (
            " ipc=recv port=5103 id=40000000 size=192 kr=0 sender=114  audit-pid=15 audit-uid=501 audit-gid=501 "
            "audit-version=16  ipc=aux size=40 worker=3 flags=6e4002 events=1\n" +
            MSG + f"500040001 280000012 {rbs_port} 2000000000000000 1 0 0 vector=332+0/0+0 "
            f"ipc=broker-task-copy pid={app_pid} version={app_ver} ipc=send port={rbs_port} id=20000000 size=332 kr=0 -> 0\n"
        )
        sb = (
            MSG + f"500100231 200131513 {rx_port}00003703 4000000000000603 0 56ff0000000000 0 "
            "vector=192+40/0+0 ipc=send port=3703 id=40000000 size=192 kr=0 -> 0\n"
            f" ipc=recv port={rx_port} id=20000000 size=336 kr=0 sender=108  audit-pid=10 audit-uid=0 audit-gid=0 "
            f"audit-version=23  ipc=broker-task-received pid={app_pid} version={app_ver} live={int(live)}resumed thread=2 -> 0\n"
            f" ipc=recv port=3903 id=77494e74 size=104 kr=0 sender={app_task}  audit-pid={app_pid} audit-uid=501 "
            f"audit-gid=501 audit-version={app_ver} worker=7 flags=6e4006 events=1\n"
        )
        return rbs, sb

    @staticmethod
    def _qc_commit_and_sync(app_pid, app_ver, app_task, *, app_port="ca03", bb_port="47903",
                            reply_port="12c03", bb_reply="4c103", resumed_sync=False):
        c_tx = MSG + f"400000001 4800130013 {app_port} 9c4200000603 0 0 0 ipc=send port={app_port} id=9c42 size=72 kr=0 -> 0\n"
        s_tx = (
            MSG + f"400000001 4480130013 {app_port} 9d0900000603 1 0 0 ipc=send port={app_port} id=9d09 size=68 kr=0 -> 0\n" +
            MSG + f"400000102 0 0 0 {reply_port}00000000 68 3e8 -> waiting thread=1\n" +
            f" ipc=recv port={reply_port} id=73796e63 size=36 kr=0 sender=111  audit-pid=45 audit-uid=501 "
            f"audit-gid=501 audit-version=57 resumed thread=1 -> 0\n"
        )
        c_rx = (
            f" ipc=recv port={bb_port} id=9c42 size=72 kr=0 sender={app_task}  audit-pid={app_pid} audit-uid=501 "
            f"audit-gid=501 audit-version={app_ver} worker=5 flags=6e4004 events=1\n"
        )
        if resumed_sync:
            s_in = (f" ipc=recv port={bb_port} id=9d09 size=68 kr=0 sender={app_task}  audit-pid={app_pid} "
                    f"audit-uid=501 audit-gid=501 audit-version={app_ver} resumed thread=35 -> 0\n")
        else:
            s_in = (MSG + f"50300080e 200000000 0 0 a20300000000 2 0 vector=0+0/16384+128 "
                    f"ipc=recv port={bb_port} id=9d09 size=68 kr=0 sender={app_task}  audit-pid={app_pid} "
                    f"audit-uid=501 audit-gid=501 audit-version={app_ver}  -> 0\n")
        s_ans = MSG + f"400000001 2400000012 {bb_reply} 73796e6300000000 0 0 0 ipc=send port={bb_reply} id=73796e63 size=36 kr=0 -> 0\n"
        return c_tx + s_tx, c_rx + s_in + s_ans

    def test_nsird_icon_save_and_real_24c69_ipc_variants(self):
        # 1. NSIRD_SpringBoard_* temp dir under /var/mobile/tmp/ must verify atomic IconState save.
        (self.folder / "startup.stderr.log").write_text(STARTUP, encoding="utf-8")
        workers = self.folder / "workers"
        workers.mkdir()
        directory = self.folder / "var/mobile/Library/SpringBoard"
        directory.mkdir(parents=True)
        data = plistlib.dumps({"iconLists": [["com.apple.Preferences"]]}, fmt=plistlib.FMT_BINARY)
        (directory / "DesiredIconState.plist").write_bytes(data)
        tmp = "/var/mobile/tmp/NSIRD_SpringBoard_XLgO59"
        nsird_save = (
            "pc=a open[5] 11 40100000 0 path=/var/mobile/Library/SpringBoard -> 7\n"
            f"pc=a mkdir[136] 12 1c0 path={tmp} -> 0\n"
            f"pc=a open[5] 13 40100000 0 path={tmp}/ -> 8\n"
            "pc=a openat_dprotected_np[218] 8 14 a02 4 0 1b6 ffffffff path=DesiredIconState.plist -> 9\n"
            f"pc=a write[4] 9 15 {len(data):x} -> {len(data):x}\n"
            "pc=a fsync[95] 9 -> 0\n"
            "pc=a renameat[465] 8 16 7 17 path=DesiredIconState.plist path=DesiredIconState.plist -> 0\n"
        )
        (workers / "15.stderr.log").write_text(SPRING_IMAGE + nsird_save, encoding="utf-8")
        report = phase5a.inspect_boot(self.folder, [UUID])
        self.assertEqual(report["preferencesInFinalIconState"],
                         {"DesiredIconState.plist": {"pageIndex0": 0, "iconIndex0": 0}})
        # Negative: mismatched NSIRD temp dir between mkdir and open must be rejected.
        bad_save = nsird_save.replace(f"path={tmp}/", "path=/var/mobile/tmp/NSIRD_SpringBoard_OTHER1/")
        (workers / "15.stderr.log").write_text(SPRING_IMAGE + bad_save, encoding="utf-8")
        self.assertNotIn("preferencesInFinalIconState", phase5a.inspect_boot(self.folder, [UUID]))

        # 2. HID queue interleaved display reply (id=5b91df) on distinct port from same backboardd peer.
        call = (MSG + "400304003 3480131513 260300009403 1117f00000603 260300000001 30 0 "
                "ipc=send port=9403 id=1117f size=52 kr=0 -> waiting thread=2\n")
        disp_interleaved = (" ipc=recv port=1f03 id=5b91df size=36 kr=0 sender=111  "
                            "audit-pid=45 audit-uid=501 audit-gid=501 audit-version=57 ")
        reply = (" ipc=recv port=2603 id=111e3 size=44 kr=0 sender=111  audit-pid=45 audit-uid=501 "
                 "audit-gid=501 audit-version=57  ipc=entry size=32768 " + disp_interleaved + "resumed thread=2 -> 0\n")
        incoming = (" ipc=recv port=2a403 id=1117f size=52 kr=0 sender=114  audit-pid=15 audit-uid=501 "
                    "audit-gid=501 audit-version=16 worker=6 flags=6e4005 events=1\n")
        entry = (MSG + "200000003 4480001513 2550300000103 12d100000000 2550300000001 40 0 "
                 "memory-entry=0+8000 permission=60003 mig=4817 ndr=0 arg0=0 arg1=1245184 kr=0 -> 0\n")
        sent = (MSG + "400000001 2880000012 2b303 111e300000000 1 0 0 "
                "ipc=send port=2b303 id=111e3 size=40 kr=0 -> 0\n")
        (workers / "15.stderr.log").write_text(SPRING_IMAGE + call + reply, encoding="utf-8")
        (workers / "45.stderr.log").write_text(PROXY_IMAGE + BACK_IMAGE + incoming + entry + sent, encoding="utf-8")
        hid_q = phase5a.inspect_boot(self.folder, [UUID])["services"]["com.apple.SpringBoard"]["attempts"][0]["milestones"].get("ioHidQueue")
        self.assertIsNotNone(hid_q)
        # Negative: wrong sender/pid/port on interleaved 5b91df must reject ioHidQueue.
        for bad_disp in (disp_interleaved.replace("port=1f03", "port=2603"),
                         disp_interleaved.replace("audit-pid=45", "audit-pid=46"),
                         disp_interleaved.replace("sender=111", "sender=112")):
            (workers / "15.stderr.log").write_text(SPRING_IMAGE + call + reply.replace(disp_interleaved, bad_disp), encoding="utf-8")
            self.assertNotIn("ioHidQueue", phase5a.inspect_boot(self.folder, [UUID])["services"]["com.apple.SpringBoard"]["attempts"][0]["milestones"])

        # 3. 24C69 QuartzCore sync resumed delivery, worker flags=6e4004/5/6, joined 7584, and gettid retry.
        tx_resumed, rx_resumed = self._qc_commit_and_sync(38, 61, 136, resumed_sync=True)
        retry_wait = MSG + "400000001 4800130013 ca03 9c4200000603 0 0 0 ipc=send-wait port=ca03 id=9c42 size=72 -> waiting thread=34\n"
        retry_gettid = " ipc=send port=ca03 id=9c42 size=72 kr=0pc=23fd897e8 gettid[286] 17ffffd960 17ffffd964 -> errno 3\nresumed thread=34 -> 0\n"
        send_7584 = MSG + "400000001 1da080130013 ca03 9c4200000603 1 0 0 ipc=send port=ca03 id=9c42 size=7584 kr=0 -> 0\n"
        rx_7584_joined = (
            " ipc=recv port=47903 id=9c42 size=7584 kr=0 sender=136  audit-pid=38 audit-uid=501 audit-gid=501 audit-version=61 "
            " ipc=recv port=44403 id=10000000 size=1136 kr=0 sender=136  audit-pid=38 audit-uid=501 audit-gid=501 audit-version=61 "
            "worker=5 flags=6e4004 events=1\n"
        )
        rx_72_w6 = " ipc=recv port=47903 id=9c42 size=72 kr=0 sender=136  audit-pid=38 audit-uid=501 audit-gid=501 audit-version=61 worker=9 flags=6e4005 events=1\n"
        ev = self.quartzcore_evidence(tx_resumed + retry_wait + retry_gettid + send_7584, rx_resumed + rx_72_w6 + rx_7584_joined)
        self.assertEqual(len(ev["quartzCoreSync"]), 1)
        self.assertEqual([c["bytes"] for c in ev["quartzCore9c42"]], [72, 72, 7584])
        # Negative: wrong audit on joined 7584 or unresumed gettid retry must reject 9c42.
        bad_ev = self.quartzcore_evidence(tx_resumed + retry_wait + retry_gettid.replace("resumed thread=34 -> 0\n", ""),
                                          rx_resumed + rx_72_w6)
        self.assertNotIn("quartzCore9c42", bad_ev or {})

    def check_action_ticks(self, mode, action):
        path = self.folder / "startup.stderr.log"
        original = path.read_text(encoding="utf-8")
        stamp = "window-scanout pid=45 version=57 token=1 surface=42"
        timed = original.replace("system-paint ", f"{stamp} sequence=1 tick=1500\nsystem-paint ").replace(
            "window-hid swipe-up sequence=2\n",
            f"{stamp} sequence=2 tick=1900\nwindow-hid swipe-up sequence=2 tick=2000\n"
            f"{stamp} sequence=3 tick=2300\n")

        def measure(log):
            path.write_text(log, encoding="utf-8")
            timing = {}
            phase5a.inspect_boot(self.folder, [UUID], "2x2", window=True, timing=timing,
                                 mode=mode, start_tick=1000, end_tick=3000)
            return timing

        self.assertEqual(measure(timed), dict(windowClockSource="GetTickCount64", firstWindowPaintMs=500,
                                              firstInputMs=1000, firstGuestResponseMs=1300,
                                              action=action, operable=True))
        for bad in (original, timed.replace("tick=2000", "tick=1800"), timed.replace("tick=2300", "tick=1999"),
                    timed.replace("tick=2300", "tick=3100"), timed + f"{stamp} sequence=3 tick=2400\n",
                    timed.replace(f"{stamp} sequence=3", f"{stamp.replace('version=57', 'version=58')} sequence=3")):
            self.assertNotIn("firstGuestResponseMs", measure(bad))
        path.write_text(original, encoding="utf-8")

    def test_setup_resume_with_inline_foreground_identity(self):
        for pid, version, result, requested, succeeded in (
            (38, 61, "0", True, True), (38, 61, "errno 3", True, False),
            (39, 61, "0", False, False), (38, 62, "0", False, False),
        ):
            with self.subTest(pid=pid, version=version, result=result):
                report = self._build_full_session(
                    rbs_extra=f"pc=23fd88e08 pid_resume[434] 26 ipc=foreground-task pid={pid} version={version} -> {result}\n"
                              "pc=a pid_suspend[433] 26 -> 0\n",
                    apps=[(38, 61, 136, "Setup", "")],
                )
                lifecycle = report["firstBootReadiness"]["setupLifecycle"]
                self.assertEqual(lifecycle["resumeRequested"], requested)
                self.assertEqual(lifecycle["resumeSucceeded"], succeeded)
                self.assertTrue(lifecycle["suspendSucceeded"])
                self.assertFalse(lifecycle["postSwipeReactivated"])

    def test_setup_suspend_alone_requires_success_to_confirm_background(self):
        for result, succeeded in (("errno 4e", False), ("0", True)):
            with self.subTest(result=result):
                report = self._build_full_session(
                    rbs_extra=f"pc=a pid_suspend[433] 26 -> {result}\n",
                    apps=[(38, 61, 136, "Setup", "")],
                )
                lifecycle = report["firstBootReadiness"]["setupLifecycle"]
                self.assertTrue(lifecycle["suspendRequested"])
                self.assertEqual(lifecycle["suspendSucceeded"], succeeded)
                self.assertEqual(lifecycle["backgroundedUnderLock"], succeeded)

    def test_first_boot_readiness_distinguishes_welcome_passcode_and_setup_onboarding(self):
        # Case A: Welcome CoverSheet only (no swipe, AKS missing, keybagd init exited 71).
        cs_open = "pc=a open[5] 17ffffd7a0 4 0 path=/System/Library/PrivateFrameworks/CoverSheet.framework/CoverSheet.loctable -> 7\n"
        rbs_p, sb_p = self._broker_pair(38, 61, 136)
        tx1, rx1 = self._qc_commit_and_sync(38, 61, 136)
        detach_tx = MSG + "400000001 1800130013 ca03 9d0b00000603 0 0 0 ipc=send port=ca03 id=9d0b size=24 kr=0 -> 0\n"
        detach_rx = " ipc=recv port=47903 id=9d0b size=24 kr=0 sender=136  audit-pid=38 audit-uid=501 audit-gid=501 audit-version=61 resumed thread=35 -> 0\n"
        rbs_susp = "pc=a pid_suspend[433] 26 -> errno 4e\n"
        rep_welcome = self._build_full_session(
            sb_extra=cs_open + sb_p,
            rbs_extra=rbs_p + rbs_susp,
            bb_extra=rx1 + detach_rx,
            apps=[(38, 61, 136, "Setup", tx1 + detach_tx)],
            keybag_direct_exit=71, aks_missing=True, sb_aks_kr=-536870160,
        )
        fbr = rep_welcome["firstBootReadiness"]
        self.assertEqual(fbr["screenState"], "welcome-coversheet")
        self.assertFalse(fbr["appleKeyStoreReady"])
        self.assertEqual(fbr["keybagDirectInitExitCode"], 71)
        self.assertIsNotNone(fbr["launchdAppleKeyStoreMissingLine"])
        self.assertFalse(fbr["passcodeGateDetected"])
        self.assertTrue(fbr["setupLifecycle"]["warmupReady"])
        self.assertTrue(fbr["setupLifecycle"]["backgroundedUnderLock"])
        self.assertTrue(fbr["setupLifecycle"]["detached9d0b"])
        self.assertTrue(fbr["setupLifecycle"]["suspendRequested"])
        self.assertFalse(fbr["setupLifecycle"]["suspendSucceeded"])
        self.assertFalse(fbr["setupLifecycle"]["postSwipeReactivated"])

        # Case B: Swipe-up lands on Passcode Gate (LocalAuthenticationPrivateUI + TelephonyUI-10).
        touch_open = "pc=a open[5] 17ffffcff0 4 0 path=/System/Library/EventTimingProfiles/D27.Touch.plist -> b\n"
        la_open = "pc=a open[5] 17ffffc200 4 0 path=/System/Library/PrivateFrameworks/LocalAuthenticationPrivateUI.framework/checkmark.caml -> b\n"
        keypad = "pc=a open[5] 5001e4800 0 0 path=/var/mobile/Library/Caches/TelephonyUI-10/en-1---white.png -> b\n"
        seq2 = SCANOUT.replace("sequence=1", "sequence=2")
        seq3 = SCANOUT.replace("sequence=1", "sequence=3")
        rep_passcode = self._build_full_session(
            extra_startup="window-hid swipe-up sequence=2\n",
            sb_extra=cs_open + sb_p + touch_open + la_open + keypad,
            rbs_extra=rbs_p + rbs_susp,
            bb_extra=rx1 + detach_rx + seq2 + WAKE + WAKE.replace("wake", "drained") + seq3,
            apps=[(38, 61, 136, "Setup", tx1 + detach_tx)],
            keybag_direct_exit=71, aks_missing=True, sb_aks_kr=-536870160,
        )
        fbr_p = rep_passcode["firstBootReadiness"]
        self.assertEqual(fbr_p["screenState"], "passcode-gate")
        self.assertTrue(fbr_p["passcodeGateDetected"])
        self.assertFalse(fbr_p["setupLifecycle"]["postSwipeReactivated"])

        # Case C: Authentic Setup onboarding reached after swipe-up WITH realistic 0x9d0b
        # under-lock detach -> post-swipe reactivation on a new distinct QuartzCore port pair.
        tx2, rx2 = self._qc_commit_and_sync(38, 61, 136, app_port="ce03", bb_port="4a903",
                                            reply_port="13103", bb_reply="4c203", resumed_sync=True)
        sb_post_ipc = (" ipc=recv port=3d703 id=20000000 size=44 kr=0 sender=136  audit-pid=38 audit-uid=501 "
                       "audit-gid=501 audit-version=61 worker=18 flags=6e4006 events=1\n")
        rep_setup = self._build_full_session(
            extra_startup="window-hid swipe-up sequence=2\n",
            sb_extra=cs_open + sb_p + touch_open + sb_post_ipc,
            rbs_extra=rbs_p + "pc=a pid_suspend[433] 26 -> 0\npc=a pid_resume[434] 26 -> 0\n",
            bb_extra=rx1 + detach_rx + seq2 + WAKE + WAKE.replace("wake", "drained") + rx2 + seq3,
            apps=[(38, 61, 136, "Setup", tx1 + detach_tx + tx2)],
            keybag_direct_exit=0, aks_missing=False, sb_aks_kr=0,
        )
        fbr_s = rep_setup["firstBootReadiness"]
        self.assertTrue(fbr_s["appleKeyStoreReady"])
        self.assertEqual(fbr_s["keybagDirectInitExitCode"], 0)
        self.assertFalse(fbr_s["passcodeGateDetected"])
        self.assertEqual(fbr_s["screenState"], "setup-onboarding")
        self.assertTrue(fbr_s["setupLifecycle"]["detached9d0b"])
        self.assertTrue(fbr_s["setupLifecycle"]["postSwipeReactivated"])
        self.check_action_ticks("manual", "setup-swipe")
        self.assertTrue(fbr_s["setupLifecycle"]["suspendSucceeded"])
        self.assertTrue(fbr_s["setupLifecycle"]["resumeSucceeded"])
        setup_bb = rep_setup["applications"]["com.apple.purplebuddy"]["attempts"][0]["backboardd"]
        self.assertEqual(len(setup_bb["quartzCoreSync"]), 2)
        self.assertTrue(setup_bb["quartzCoreSync"][1]["postDetach"])
        self.assertEqual(len(setup_bb["quartzCoreResumed9c42"]), 1)

        # Negative: reusing the retired (detached) QuartzCore port after 0x9d0b must be rejected.
        tx2_same, rx2_same = self._qc_commit_and_sync(38, 61, 136, app_port="ca03", bb_port="47903",
                                                      reply_port="13103", bb_reply="4c203", resumed_sync=True)
        rep_reused_port = self._build_full_session(
            extra_startup="window-hid swipe-up sequence=2\n",
            sb_extra=cs_open + sb_p + touch_open + sb_post_ipc,
            rbs_extra=rbs_p + "pc=a pid_suspend[433] 26 -> 0\npc=a pid_resume[434] 26 -> 0\n",
            bb_extra=rx1 + detach_rx + seq2 + WAKE + WAKE.replace("wake", "drained") + rx2_same + seq3,
            apps=[(38, 61, 136, "Setup", tx1 + detach_tx + tx2_same)],
            keybag_direct_exit=0, aks_missing=False, sb_aks_kr=0,
        )
        self.assertFalse(rep_reused_port["firstBootReadiness"]["setupLifecycle"]["postSwipeReactivated"])

        # Strict negative: passcode UI present even with post-swipe IPC must NOT classify as setup-onboarding.
        rep_neg = self._build_full_session(
            extra_startup="window-hid swipe-up sequence=2\n",
            sb_extra=cs_open + sb_p + touch_open + la_open + sb_post_ipc,
            rbs_extra=rbs_p + "pc=a pid_suspend[433] 26 -> 0\npc=a pid_resume[434] 26 -> 0\n",
            bb_extra=rx1 + detach_rx + seq2 + WAKE + WAKE.replace("wake", "drained") + rx2 + seq3,
            apps=[(38, 61, 136, "Setup", tx1 + detach_tx + tx2)],
            keybag_direct_exit=0, aks_missing=False, sb_aks_kr=0,
        )
        self.assertEqual(rep_neg["firstBootReadiness"]["screenState"], "passcode-gate")
        self.assertFalse(rep_neg["firstBootReadiness"]["setupLifecycle"]["postSwipeReactivated"])

    def test_setup_watchdog_0x8badf00d_detection_and_negative_rejection(self):
        rbs_p, sb_p = self._broker_pair(40, 66, 138)
        tx1, rx1 = self._qc_commit_and_sync(40, 66, 138)
        wd = "pc=23fd9711c terminate_with_payload[520] 28 a 8badf00d 0 0 5004c8f18 0 -> errno 4e\n"
        rep = self._build_full_session(
            sb_extra=sb_p, rbs_extra=rbs_p + wd, bb_extra=rx1,
            apps=[(40, 66, 138, "Setup", tx1)],
        )
        sl = rep["firstBootReadiness"]["setupLifecycle"]
        self.assertTrue(sl["watchdogDetected"])
        self.assertTrue(sl["terminatedUnexpectedly"])
        self.assertFalse(sl["warmupReady"])
        att = rep["applications"]["com.apple.purplebuddy"]["attempts"][0]
        self.assertEqual(att["watchdogViolations"], [{"line": 6, "namespace": 10, "code": "0x8badf00d", "ok": False, "errno": 78}])
        # Negative: watchdog targeting a different PID (0x29 = 41) must not taint Setup (PID 40).
        rep_other = self._build_full_session(
            sb_extra=sb_p, rbs_extra=rbs_p + wd.replace(" 28 ", " 29 "), bb_extra=rx1,
            apps=[(40, 66, 138, "Setup", tx1)],
        )
        self.assertFalse(rep_other["firstBootReadiness"]["setupLifecycle"]["watchdogDetected"])
        self.assertTrue(rep_other["firstBootReadiness"]["setupLifecycle"]["warmupReady"])

    def test_settings_round_trip_warm_vs_cold_and_strict_negatives(self):
        # Stage 1: Preferences (PID 50, v80, task 150) launches -> QC sync -> scanout seq=2
        # Stage 2: Swipe-up at seq=2 -> RBS suspend (0x32=50) + SplashBoard snapshot -> scanout seq=3 (Home)
        # Stage 3A (Warm): Same PID 50 -> RBS resume -> post-Home QC commit+sync -> scanout seq=4
        # Includes both continuous context AND post-0x9d0b detach context recreation on new distinct ports.
        rbs_p, sb_p = self._broker_pair(50, 80, 150)
        tx1, rx1 = self._qc_commit_and_sync(50, 80, 150, app_port="ca03", bb_port="47903", reply_port="12c03", bb_reply="4c103")
        tx2, rx2 = self._qc_commit_and_sync(50, 80, 150, app_port="ca03", bb_port="47903", reply_port="13103", bb_reply="4c203", resumed_sync=True)
        detach_tx = MSG + "400000001 1800130013 ca03 9d0b00000603 0 0 0 ipc=send port=ca03 id=9d0b size=24 kr=0 -> 0\n"
        detach_rx = " ipc=recv port=47903 id=9d0b size=24 kr=0 sender=150  audit-pid=50 audit-uid=501 audit-gid=501 audit-version=80 resumed thread=35 -> 0\n"
        tx2_new, rx2_new = self._qc_commit_and_sync(50, 80, 150, app_port="cf03", bb_port="49903", reply_port="13103", bb_reply="4c203", resumed_sync=True)
        seq2 = SCANOUT.replace("sequence=1", "sequence=2")
        seq3 = SCANOUT.replace("sequence=1", "sequence=3")
        seq4 = SCANOUT.replace("sequence=1", "sequence=4")
        snap_dir = ("pc=a mkdirat[475] fffffffe 3283020e0 1ff path=/private/var/mobile/Containers/Data/Application/"
                    "091090E5-55FC-475B-9A42-9D540EF0D76A/Library/SplashBoard/Snapshots/sceneID:com.apple.Preferences-default -> 0\n")
        rbs_warm = "pc=a pid_suspend[433] 32 -> 0\npc=a setpriority[96] 6 32 6 -> 0\npc=a pid_resume[434] 32 -> 0\npc=a setpriority[96] 6 32 1 -> 0\n"
        drain = WAKE.replace("wake", "drained")
        for app_tx, bb_rx in ((tx1 + tx2, rx1 + seq2 + WAKE + drain + seq3 + rx2 + seq4),
                              (tx1 + detach_tx + tx2_new, rx1 + seq2 + WAKE + drain + detach_rx + seq3 + rx2_new + seq4)):
            rep_warm = self._build_full_session(
                extra_startup="window-hid swipe-up sequence=2\n",
                sb_extra=sb_p + snap_dir,
                rbs_extra=rbs_p + rbs_warm,
                bb_extra=bb_rx,
                apps=[(50, 80, 150, "Preferences", app_tx)],
            )
            srt = rep_warm["settingsRoundTrip"]
            self.assertTrue(srt["launched"])
            self.assertTrue(srt["firstFrameSynced"])
            self.assertTrue(srt["returnedToHome"])
            self.assertTrue(srt["reactivated"])
            self.assertEqual(srt["reactivationKind"], "warm")
            self.assertTrue(srt["roundTripVerified"])
            self.check_action_ticks("skip-setup", "settings-to-home")
            self.check_action_ticks("reuse-data", "settings-to-home")
            self.assertFalse(srt["terminatedUnexpectedly"])
            self.assertEqual(srt["verifiedAttemptCount"], 1)

        # Stage 3B (Cold relaunch): Second spawn PID 51 (v85, task 155) after Home scanout seq=3 -> must classify "cold-relaunch".
        rbs_p2, sb_p2 = self._broker_pair(51, 85, 155, rx_port="b903", rbs_port="15203")
        tx_cold, rx_cold = self._qc_commit_and_sync(51, 85, 155, app_port="cb03", bb_port="48903", reply_port="14103", bb_reply="4d103")
        rep_cold = self._build_full_session(
            extra_startup="window-hid swipe-up sequence=2\n",
            sb_extra=sb_p + snap_dir + sb_p2,
            rbs_extra=rbs_p + "pc=a pid_suspend[433] 32 -> 0\n" + rbs_p2,
            bb_extra=rx1 + seq2 + WAKE + drain + seq3 + rx_cold + seq4,
            apps=[(50, 80, 150, "Preferences", tx1 + "pc=a exit[1] 0 -> 0\n"),
                  (51, 85, 155, "Preferences", tx_cold)],
        )
        srt_cold = rep_cold["settingsRoundTrip"]
        self.assertTrue(srt_cold["roundTripVerified"])
        self.assertFalse(srt_cold["terminatedUnexpectedly"])
        self.assertEqual(srt_cold["reactivationKind"], "cold-relaunch")
        self.assertEqual(srt_cold["verifiedAttemptCount"], 2)

        # Strict negatives for Settings round-trip:
        # 0) Launch-time pid_resume/role=1 with ONLY splashBoardSnapshot (no suspend or role=6 drop) MUST fail warm reactivation.
        rbs_launch_only = "pc=a pid_resume[434] 32 -> 0\npc=a setpriority[96] 6 32 1 -> 0\n"
        rep_launch_resume = self._build_full_session(
            extra_startup="window-hid swipe-up sequence=2\n",
            sb_extra=sb_p + snap_dir,
            rbs_extra=rbs_p + rbs_launch_only,
            bb_extra=rx1 + seq2 + WAKE + drain + seq3 + rx2 + seq4,
            apps=[(50, 80, 150, "Preferences", tx1 + tx2)],
        )
        self.assertTrue(rep_launch_resume["settingsRoundTrip"]["returnedToHome"])
        self.assertFalse(rep_launch_resume["settingsRoundTrip"]["reactivated"])
        self.assertEqual(rep_launch_resume["settingsRoundTrip"]["reactivationKind"], "none")
        self.assertFalse(rep_launch_resume["settingsRoundTrip"]["roundTripVerified"])

        # 0b) Mismatched or non-monotonic backboardd system-scanout MUST fail closed (reject scanout progression).
        for bad_scanout in (seq4.replace("pid=45", "pid=46"), seq4.replace("version=57", "version=58"),
                            seq4.replace("sequence=4", "sequence=3"), seq4.replace("sequence=4", "sequence=4294967296")):
            rep_bad_so = self._build_full_session(
                extra_startup="window-hid swipe-up sequence=2\n",
                sb_extra=sb_p + snap_dir,
                rbs_extra=rbs_p + rbs_warm,
                bb_extra=rx1 + seq2 + WAKE + drain + seq3 + rx2 + bad_scanout,
                apps=[(50, 80, 150, "Preferences", tx1 + tx2)],
            )
            self.assertFalse(rep_bad_so["settingsRoundTrip"]["roundTripVerified"])
        # 1) Missing RBS resume / focal role elevation (pid_resume returns ESRCH) -> warm reactivation MUST fail.
        rep_no_resume = self._build_full_session(
            extra_startup="window-hid swipe-up sequence=2\n",
            sb_extra=sb_p + snap_dir,
            rbs_extra=rbs_p + "pc=a pid_suspend[433] 32 -> errno 4e\npc=a pid_resume[434] 32 -> errno 3\n",
            bb_extra=rx1 + seq2 + WAKE + drain + seq3 + rx2 + seq4,
            apps=[(50, 80, 150, "Preferences", tx1 + tx2)],
        )
        self.assertFalse(rep_no_resume["settingsRoundTrip"]["reactivated"])
        self.assertEqual(rep_no_resume["settingsRoundTrip"]["reactivationKind"], "none")
        self.assertFalse(rep_no_resume["settingsRoundTrip"]["roundTripVerified"])

        # 2) Missing post-reactivation scanout (no seq4 after rx2) -> MUST fail.
        rep_no_scanout = self._build_full_session(
            extra_startup="window-hid swipe-up sequence=2\n",
            sb_extra=sb_p + snap_dir,
            rbs_extra=rbs_p + rbs_warm,
            bb_extra=rx1 + seq2 + WAKE + drain + seq3 + rx2,
            apps=[(50, 80, 150, "Preferences", tx1 + tx2)],
        )
        self.assertFalse(rep_no_scanout["settingsRoundTrip"]["reactivated"])
        self.assertFalse(rep_no_scanout["settingsRoundTrip"]["roundTripVerified"])

        # 3) Crash (stop pc=) on Preferences before/after reactivation -> MUST fail.
        rep_crash = self._build_full_session(
            extra_startup="window-hid swipe-up sequence=2\n",
            sb_extra=sb_p + snap_dir,
            rbs_extra=rbs_p + rbs_warm,
            bb_extra=rx1 + seq2 + WAKE + drain + seq3 + rx2 + seq4,
            apps=[(50, 80, 150, "Preferences", tx1 + tx2 + STOP)],
        )
        self.assertTrue(rep_crash["settingsRoundTrip"]["terminatedUnexpectedly"])
        self.assertFalse(rep_crash["settingsRoundTrip"]["roundTripVerified"])

        # 4) Watchdog 0x8badf00d on Preferences -> MUST fail.
        wd_p = "pc=23fd9711c terminate_with_payload[520] 32 a 8badf00d 0 0 5004c8f18 0 -> 0\n"
        rep_wd = self._build_full_session(
            extra_startup="window-hid swipe-up sequence=2\n",
            sb_extra=sb_p + snap_dir,
            rbs_extra=rbs_p + rbs_warm + wd_p,
            bb_extra=rx1 + seq2 + WAKE + drain + seq3 + rx2 + seq4,
            apps=[(50, 80, 150, "Preferences", tx1 + tx2)],
        )
        self.assertTrue(rep_wd["settingsRoundTrip"]["watchdogDetected"])
        self.assertFalse(rep_wd["settingsRoundTrip"]["roundTripVerified"])

        # 5) Swipe happened BEFORE Preferences first frame -> returnToHome MUST fail.
        rep_early_swipe = self._build_full_session(
            extra_startup="window-hid swipe-up sequence=1\n",
            sb_extra=sb_p + snap_dir,
            rbs_extra=rbs_p + rbs_warm,
            bb_extra=WAKE + drain + rx1 + seq2 + rx2 + seq3,
            apps=[(50, 80, 150, "Preferences", tx1 + tx2)],
        )
        self.assertFalse(rep_early_swipe["settingsRoundTrip"]["returnedToHome"])
        self.assertFalse(rep_early_swipe["settingsRoundTrip"]["roundTripVerified"])

    def test_settings_warm_requires_successful_background_before_foreground(self):
        rbs, sb = self._broker_pair(50, 80, 150)
        tx1, rx1 = self._qc_commit_and_sync(50, 80, 150)
        tx2, rx2 = self._qc_commit_and_sync(50, 80, 150, reply_port="13103", bb_reply="4c203", resumed_sync=True)
        seq2, seq3, seq4 = (SCANOUT.replace("sequence=1", f"sequence={seq}") for seq in (2, 3, 4))
        snapshot = ("pc=a mkdirat[475] fffffffe 3283020e0 1ff path=/private/var/mobile/Containers/Data/Application/"
                    "091090E5-55FC-475B-9A42-9D540EF0D76A/Library/SplashBoard/Snapshots/sceneID:com.apple.Preferences-default -> 0\n")
        for background, foreground in (("pid_suspend[433] 32", "pid_resume[434] 32"),
                                       ("setpriority[96] 6 32 6", "setpriority[96] 6 32 1")):
            failed = f"pc=a {background} -> errno 4e\n"
            dropped = f"pc=a {background} -> 0\n"
            restored = f"pc=a {foreground} -> 0\n"
            for ops, snap, home, warm in (
                (failed + restored, "", False, False),
                (failed + restored, snapshot, True, False),
                (failed + restored + dropped, "", True, False),
                (dropped + f"pc=a {foreground} -> errno 3\n", "", True, False),
                (dropped + restored, "", True, True),
            ):
                with self.subTest(ops=ops, snapshot=bool(snap)):
                    report = self._build_full_session(
                        extra_startup="window-hid swipe-up sequence=2\n",
                        sb_extra=sb + snap,
                        rbs_extra=rbs + ops,
                        bb_extra=rx1 + seq2 + WAKE + WAKE.replace("wake", "drained") + seq3 + rx2 + seq4,
                        apps=[(50, 80, 150, "Preferences", tx1 + tx2)],
                    )
                    rt = report["settingsRoundTrip"]
                    self.assertTrue(rt["firstFrameSynced"])
                    self.assertEqual(rt["returnedToHome"], home)
                    self.assertEqual(rt["reactivated"], warm)
                    self.assertEqual(rt["reactivationKind"], "warm" if warm else "none")
                    self.assertEqual(rt["roundTripVerified"], warm)

    def test_runtime_exit_classification_covers_boot_shutdown_and_legacy_125(self):
        # Structured boot-shutdown trace line takes precedence when valid.
        (self.folder / "startup.stderr.log").write_text(
            STARTUP + "boot-shutdown reason=window-close exit=0\n", encoding="utf-8"
        )
        rep = phase5a.inspect_boot(self.folder, [UUID])
        rep["runtimeExitCode"] = 0
        self.assertEqual(phase5a.classify_runtime_exit(rep), {
            "category": "window-close", "clean": True, "exitCode": 0,
            "source": "boot-shutdown", "line": len(STARTUP.splitlines()) + 1,
        })
        # Mismatched non-zero exit code with window-close is NOT clean.
        rep["runtimeExitCode"] = 125
        self.assertFalse(phase5a.classify_runtime_exit(rep)["clean"])
        # Unknown boot-shutdown reason is ignored (fail-closed) and falls back to diagnostic.
        (self.folder / "startup.stderr.log").write_text(
            STARTUP + "boot-shutdown reason=forged-reason exit=0\niuwp: guest wait exceeds execution budget\n",
            encoding="utf-8",
        )
        rep_fb = phase5a.inspect_boot(self.folder, [UUID])
        self.assertNotIn("bootShutdown", rep_fb)
        rep_fb["runtimeExitCode"] = 125
        self.assertEqual(phase5a.classify_runtime_exit(rep_fb), {
            "category": "budget-timeout", "clean": False, "exitCode": 125, "source": "diagnostic",
        })
        # Legacy diagnostic categories (no-frame, instruction-budget, guest-abort, collector-timeout, clean-exit).
        cases = [
            ({"runtimeExitCode": 0, "timedOut": False}, "clean-exit", True),
            ({"runtimeExitCode": None, "timedOut": True}, "collector-timeout", False),
            ({"runtimeExitCode": 125, "runtimeDiagnostic": {"text": "iuwp: no system display frame submitted"}}, "no-frame", False),
            ({"runtimeExitCode": 125, "runtimeDiagnostic": {"text": "iuwp: guest exceeded execution budget"}}, "instruction-budget", False),
            ({"runtimeExitCode": 125, "runtimeDiagnostic": {"text": "iuwp: guest reached execution deadline"}}, "budget-timeout", False),
            ({"runtimeExitCode": 125, "runtimeDiagnostic": {"text": "iuwp: guest abort (namespace 7, code 1)"}}, "guest-abort", False),
            ({"runtimeExitCode": 125, "runtimeDiagnostic": {"text": "iuwp: unexpected error"}}, "runtime-error-125", False),
        ]
        for sample, expected_cat, expected_clean in cases:
            with self.subTest(expected=expected_cat):
                got = phase5a.classify_runtime_exit(sample)
                self.assertEqual((got["category"], got["clean"]), (expected_cat, expected_clean))
        # Also verify main() populates exitClassification and keeps strict non-zero exit on 125.
        code, report = self.run_collector(status=125)
        self.assertEqual(code, 1)
        self.assertEqual(report["exitClassification"]["category"], "instruction-budget")
        self.assertFalse(report["exitClassification"]["clean"])

    def test_boot_modes_isolation_locking_and_timing(self):
        # 1. manual mode keeps Setup preferences absent and records monotonic timing.
        manual_ev = self.folder / "ev-manual"
        self.args[-1] = str(manual_ev)
        self.evidence = manual_ev
        code, report = self.run_collector("--boot-mode", "manual")
        self.assertEqual(code, 0)
        self.assertEqual(report["bootMode"], "manual")
        self.assertFalse(report["preparedHomePrefs"])
        self.assertFalse(report["preparedSkipSetup"])
        self.assertFalse((manual_ev / "var/mobile/Library/Preferences/com.apple.purplebuddy.plist").exists())
        timing = report["timing"]
        self.assertEqual(timing["clockSource"], "monotonic_ns")
        self.assertGreaterEqual(timing["prepMs"], 0)
        self.assertGreaterEqual(timing["guestRunMs"], 0)
        self.assertGreaterEqual(timing["verifyMs"], 0)
        self.assertGreaterEqual(timing["totalMs"], timing["guestRunMs"])
        self.assertFalse(timing["operable"])
        self.assertIsNone(timing["firstGuestResponseMs"])

        # 2. skip-setup seeds ONLY Setup completion + migration, never lock screen/display/language overrides.
        ver_file = self.root / "System/Library/CoreServices/SystemVersion.plist"
        ver_file.parent.mkdir(parents=True, exist_ok=True)
        ver_file.write_bytes(plistlib.dumps({"ProductBuildVersion": "24C69"}, fmt=plistlib.FMT_XML))
        skip_var = self.folder / "skip-var"
        skip_ev = self.folder / "ev-skip"
        self.args[-1] = str(skip_ev)
        self.evidence = skip_ev
        code, report = self.run_collector("--boot-mode", "skip-setup", "--fresh-data-dir", str(skip_var))
        self.assertEqual(code, 0)
        self.assertEqual(report["bootMode"], "skip-setup")
        self.assertTrue(report["preparedSkipSetup"])
        self.assertFalse(report["preparedHomePrefs"])
        self.assertFalse(report["preparedBGRA8"])
        pb = plistlib.loads((skip_var / "mobile/Library/Preferences/com.apple.purplebuddy.plist").read_bytes())
        self.assertTrue(pb["SetupDone"])
        self.assertTrue(pb["SetupFinishedAllSteps"])
        self.assertNotIn("Language", pb)
        self.assertNotIn("ForceNoBuddy", pb)
        self.assertFalse((skip_var / "Managed Preferences/mobile/com.apple.springboard.plist").exists())
        self.assertFalse((skip_var / "Managed Preferences/mobile/.GlobalPreferences.plist").exists())
        self.assertFalse((skip_var / "preferences/FeatureFlags/Domain/IconServices.plist").exists())
        mig = plistlib.loads((skip_var / "mobile/Library/Preferences/com.apple.migration.plist").read_bytes())
        self.assertEqual(mig["LastSystemVersion"], "24C69")

        # 3. reuse-data preserves existing preferences and refuses re-seeding options.
        sentinel = skip_var / "mobile/Library/Preferences/custom.plist"
        sentinel.write_bytes(b"keep-me")
        reuse_ev = self.folder / "ev-reuse"
        self.args[-1] = str(reuse_ev)
        self.evidence = reuse_ev
        code, report = self.run_collector("--boot-mode", "reuse-data", "--data-dir", str(skip_var))
        self.assertEqual(code, 0)
        self.assertEqual(report["bootMode"], "reuse-data")
        self.assertEqual(report["systemData"], str(skip_var))
        self.assertEqual(sentinel.read_bytes(), b"keep-me")
        self.assertFalse(report["preparedSkipSetup"])
        self.assertFalse(report["preparedHomePrefs"])

        # 4. Concurrent session lock on the same data volume is rejected.
        locked_ev = self.folder / "ev-locked"
        self.args[-1] = str(locked_ev)
        self.evidence = locked_ev
        with phase5a.lock_system_data(skip_var):
            code, report = self.run_collector("--boot-mode", "reuse-data", "--data-dir", str(skip_var))
            self.assertEqual(code, 1)
            self.assertIn("already locked", report["error"])

        # 5. Argument validation: scaled clock rejects network, reuse-data forbids seeding/fresh-data-dir.
        bad_cases = [
            ("--boot-clock-divisor", "4", "--network", "client"),
            ("--boot-mode", "reuse-data"),
            ("--boot-mode", "reuse-data", "--data-dir", str(skip_var), "--prepare-user-dirs"),
            ("--boot-mode", "reuse-data", "--data-dir", str(skip_var), "--prepare-home-prefs"),
            ("--boot-mode", "reuse-data", "--data-dir", str(skip_var), "--fresh-data-dir", str(self.folder / "x")),
            ("--boot-mode", "manual", "--prepare-home-prefs"),
            ("--boot-mode", "skip-setup", "--prepare-home-prefs"),
            ("--data-dir", str(skip_var)),
        ]
        with patch.object(subprocess, "run") as run:
            for extra in bad_cases:
                with self.subTest(extra=extra), self.assertRaises(SystemExit) as error:
                    ev = self.folder / "ev-bad"
                    phase5a.main([str(self.root), "--host", str(self.host), "--evidence-dir", str(ev), *extra])
                self.assertEqual(error.exception.code, 2)
            run.assert_not_called()

    def test_network_mode_passed_to_host(self):
        ev = self.folder / "ev-net"
        self.args[-1] = str(ev)
        self.evidence = ev
        code, report = self.run_collector("--network", "client")
        self.assertEqual(code, 0)
        self.assertEqual(report["network"], "client")
        self.assertEqual(report["command"][report["command"].index("--network") + 1], "client")

    def _write_synthetic_ipa(self, path: Path, bundle_id: str = "com.example.synth", exe_name: str = "Synth") -> Path:
        import zipfile

        macho = struct.pack("<8I", 0xFEEDFACF, 0x0100000C, 0, 2, 0, 0, 0, 0) + b"\x00" * 16
        info = plistlib.dumps(
            {
                "CFBundleIdentifier": bundle_id,
                "CFBundleExecutable": exe_name,
                "CFBundleShortVersionString": "1.0",
                "CFBundleVersion": "1",
                "MinimumOSVersion": "15.0",
            },
            fmt=plistlib.FMT_XML,
        )
        with zipfile.ZipFile(path, "w") as archive:
            archive.writestr(f"Payload/{exe_name}.app/Info.plist", info)
            archive.writestr(f"Payload/{exe_name}.app/{exe_name}", macho)
        return path

    def test_ipa_queue_clean_volume_stays_untouched(self):
        clean_var = self.folder / "clean-var"
        clean_ev = self.folder / "ev-clean-ipa"
        self.args[-1] = str(clean_ev)
        self.evidence = clean_ev
        code, report = self.run_collector("--boot-mode", "manual", "--fresh-data-dir", str(clean_var))
        self.assertEqual(code, 0)
        self.assertFalse((clean_var / "iUWP").exists())
        self.assertEqual(
            report["ipaQueue"],
            {
                "present": False,
                "envId": None,
                "pendingInstallCount": 0,
                "pendingUninstallCount": 0,
                "hasPendingIpa": False,
            },
        )

    def test_ipa_queue_offline_pending_recovers_and_manages_session_lifecycle(self):
        import os
        import sys

        repo_int = str(Path(__file__).resolve().parents[1])
        if repo_int not in sys.path:
            sys.path.insert(0, repo_int)
        from tools import system_ipa

        data_dir = self.folder / "ipa-var"
        data_dir.mkdir()
        ipa_path = self._write_synthetic_ipa(self.folder / "synth.ipa")
        queued = system_ipa.enqueue_install(data_dir, ipa_path)
        self.assertEqual(queued["delivery_mode"], "offline-import")
        req_id = queued["job"]["request_id"]
        env_id = queued["job"]["env_id"]

        # Simulate an interrupted in-flight install from a dead worker with an orphaned temp dir.
        claimed = system_ipa.process_next(data_dir, worker_pid=999_999_937, session_id="sess-dead")
        self.assertEqual(claimed["job"]["status"], "installing")
        orphan_tmp = system_ipa.queue_dir(data_dir) / system_ipa.STAGING_DIR / f"tmp-{req_id}-orphan"
        orphan_tmp.mkdir()
        self.assertFalse((system_ipa.queue_dir(data_dir) / system_ipa.SESSION_FILE).exists())

        ev_dir = self.folder / "ev-pending-ipa"
        self.args[-1] = str(ev_dir)
        self.evidence = ev_dir
        observed = {}

        def fake_run(command, *, env, stdout, stderr, **kwargs):
            # Inside iuwp.exe execution, recovery must have completed and session.json must be active.
            status = system_ipa.get_status(data_dir)
            observed["session_active"] = status["session"]["session_marker_active"]
            observed["delivery_mode"] = status["session"]["delivery_mode"]
            observed["session_pid"] = status["session"].get("session_pid")
            observed["job_status"] = status["jobs"][0]["status"]
            observed["orphan_exists"] = orphan_tmp.exists()
            (Path(env["IUWP_BOOT_TRACE_DIR"]) / "15.stderr.log").write_text(SPRING_IMAGE, encoding="utf-8")
            (Path(env["IUWP_BOOT_TRACE_DIR"]) / "45.stderr.log").write_text(PROXY_IMAGE + BACK_IMAGE, encoding="utf-8")
            stderr.write(STARTUP.encode("utf-8"))
            return subprocess.CompletedProcess(command, 0)

        with patch.object(phase5a, "executable_uuids", return_value=[UUID]), patch.object(subprocess, "run", side_effect=fake_run):
            code = phase5a.main([*self.args, "--service-profile", "full", "--boot-mode", "reuse-data",
                                 "--data-dir", str(data_dir)])
        report = json.loads((ev_dir / "phase5a.json").read_text(encoding="utf-8"))
        self.assertEqual(code, 0)
        self.assertTrue(observed["session_active"])
        self.assertEqual(observed["delivery_mode"], "hot-install")
        self.assertEqual(observed["session_pid"], os.getpid())
        self.assertEqual(observed["job_status"], "pending-install")
        self.assertFalse(observed["orphan_exists"])

        # After phase5a exits, session.json must be cleared.
        self.assertFalse((system_ipa.queue_dir(data_dir) / system_ipa.SESSION_FILE).exists())
        self.assertFalse(system_ipa.session_status(data_dir)["session_marker_active"])
        ipa_q = report["ipaQueue"]
        self.assertTrue(ipa_q["present"])
        self.assertEqual(ipa_q["envId"], env_id)
        self.assertEqual(ipa_q["pendingInstallCount"], 1)
        self.assertEqual(ipa_q["pendingUninstallCount"], 0)
        self.assertTrue(ipa_q["hasPendingIpa"])
        self.assertGreaterEqual(ipa_q["recoveredCount"], 1)
        self.assertTrue(ipa_q["sessionStarted"])
        self.assertTrue(ipa_q["sessionStopped"])

    def test_ipa_queue_session_stopped_on_timeout_and_mismatch_fails_closed(self):
        import sys

        repo_int = str(Path(__file__).resolve().parents[1])
        if repo_int not in sys.path:
            sys.path.insert(0, repo_int)
        from tools import system_ipa

        data_dir = self.folder / "ipa-timeout-var"
        data_dir.mkdir()
        ipa_path = self._write_synthetic_ipa(self.folder / "timeout.ipa", bundle_id="com.example.timeout", exe_name="TO")
        system_ipa.enqueue_install(data_dir, ipa_path)

        ev_timeout = self.folder / "ev-timeout-ipa"
        self.args[-1] = str(ev_timeout)
        self.evidence = ev_timeout

        def timeout_run(command, **kwargs):
            self.assertTrue((system_ipa.queue_dir(data_dir) / system_ipa.SESSION_FILE).exists())
            raise subprocess.TimeoutExpired(command, kwargs["timeout"])

        with patch.object(phase5a, "executable_uuids", return_value=[UUID]), patch.object(subprocess, "run", side_effect=timeout_run):
            code = phase5a.main([*self.args, "--service-profile", "full", "--boot-mode", "reuse-data",
                                 "--data-dir", str(data_dir)])
        report = json.loads((ev_timeout / "phase5a.json").read_text(encoding="utf-8"))
        self.assertEqual(code, 1)
        self.assertTrue(report["timedOut"])
        self.assertFalse((system_ipa.queue_dir(data_dir) / system_ipa.SESSION_FILE).exists())
        self.assertTrue(report["ipaQueue"]["sessionStopped"])
        self.assertTrue(report["ipaQueue"]["hasPendingIpa"])

        # Cross-environment mismatch (data_root pointing at a different directory) must fail closed.
        env_file = system_ipa.queue_dir(data_dir) / system_ipa.ENVIRONMENT_FILE
        env_data = json.loads(env_file.read_text(encoding="utf-8"))
        env_data["data_root"] = str(self.folder / "other-volume")
        env_file.write_text(json.dumps(env_data), encoding="utf-8")

        ev_bad = self.folder / "ev-bad-env"
        self.args[-1] = str(ev_bad)
        self.evidence = ev_bad
        with patch.object(phase5a, "executable_uuids", return_value=[UUID]), patch.object(subprocess, "run") as run_mock:
            code = phase5a.main([*self.args, "--service-profile", "full", "--boot-mode", "reuse-data",
                                 "--data-dir", str(data_dir)])
            run_mock.assert_not_called()
        bad_report = json.loads((ev_bad / "phase5a.json").read_text(encoding="utf-8"))
        self.assertEqual(code, 1)
        self.assertIn("cross-environment", bad_report["error"])
        self.assertTrue(bad_report["ipaQueue"]["present"])


if __name__ == "__main__":
    unittest.main()
