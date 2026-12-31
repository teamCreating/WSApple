import json
import plistlib
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import boot_ipc_waits as ipc


def identity(pid, name, version, task):
    return [f"ipc=boot-adopt port=1603 task={task}",
            f"system-image pid={pid} parent=1 uid=0 gid=0 version={version} platform=1 path=/usr/bin/{name}"]


def send(size, split=True, queued=False):
    opt = "500100231" if split else "403114207"
    receive = "0" if split else "230300000000"
    kind, result = ("send-wait", "") if queued else ("send", " kr=0")
    return (f"pc=abc mach_msg2_trap[-47] ff {opt} 200131513 230300003503 4000000000000603 {receive} 0 0 "
            f"ipc={kind} port=3503 id=40000000 size={size}{result} "
            + ("-> 0" if split else "-> waiting thread=1"))


WAIT = "pc=abc mach_msg2_trap[-47] abc 40700420e 0 3503 0 230300000000 4000 0 -> waiting thread=1"


def recv(port, pid, task, version, mid="40000000", size=328):
    return (f" ipc=recv port={port} id={mid} size={size} kr=0 sender={task}  "
            f"audit-pid={pid} audit-uid=0 audit-gid=0 audit-version={version} ")


def rpc(mid, size, port="3503"):
    return send(size, split=False).replace("40000000", mid).replace("3503", port)


class WaitTests(unittest.TestCase):
    def test_receive_hint_after_failed_handshake_is_context_only(self):
        binding = "ipc=connection-port name=7303 listener=7103 bound=1"
        hello = "ipc=send port=7103 id=77303074 size=52 kr="
        wait = WAIT.replace(" 3503 ", " 7303 ")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "workers").mkdir()
            path = root / "workers/135.stderr.log"

            def observe(*events):
                lines = identity(135, "profiled", 151, 7) + [binding, hello + "10000004", *events]
                path.write_text("\n".join(lines))
                result = ipc.analyze(root)
                self.assertFalse(result["pending"])
                return result["processes"][0]["otherWaits"]

            row, = observe(hello + "10000004", wait)
            self.assertEqual((row["receiveRemote"], row["receive"], row["timedOutHandshakeLine"]),
                             ("7303", "2303", 5))
            self.assertEqual(observe(wait, "resumed thread=1 -> 0"), [])
            for events in [(WAIT,), (wait, hello + "0"), (hello + "0", wait),
                           (binding, wait), (binding.replace("bound=1", "bound=0"), wait),
                           (wait, binding.replace("7103", "8103")),
                           (*identity(135, "other", 152, 7), wait)]:
                with self.subTest(events=events):
                    self.assertNotIn("timedOutHandshakeLine", observe(*events)[0])

    def test_handshake_timeout_and_writable_are_scoped_to_image_and_listener(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "workers").mkdir()
            hello = "ipc=send port=7103 id=77303074 size=52 kr="
            lines = identity(135, "profiled", 151, 7) + [
                send(164) + " boot-lookup=com.apple.tccd ",
                "ipc=connection-port name=7303 listener=7103 bound=1",
                hello + "10000004", "ipc=send-possible port=7803", "ipc=send-possible port=7103",
                hello + "0", hello.replace("size=52", "size=56") + "0",
            ] + identity(135, "other", 160, 7) + ["ipc=send-possible port=7103", hello + "0"]
            (root / "workers/135.stderr.log").write_text("\n".join(lines))
            first, retry, later = ipc.analyze(root)["processes"][0]["xpcHandshakes"]
            self.assertEqual(first["nearbyLookup"], dict(line=3, service="com.apple.tccd"))
            self.assertEqual((first["kr"], first["nextWritableLine"]), ("10000004", 7))
            self.assertEqual(retry["kr"], "0")
            self.assertNotIn("nextWritableLine", retry)
            self.assertNotIn("nearbyLookup", later)
            self.assertNotIn("bindingLine", later)

    def test_display_reply_status_is_distinct_from_receive_status(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "workers").mkdir()
            short = recv("14", 58, 10, 109, "9d8c", 36)
            lines = identity(114, "chronod", 122, 6) + [
                short, short + " display-list-kr=-308 ", recv("14", 58, 10, 109, "9d8c", 56),
                recv("14", 58, 10, 110, "9d8c", 36) + " display-list-kr=4 "]
            (root / "workers/114.stderr.log").write_text("\n".join(lines))
            first, second = ipc.analyze(root)["processes"][0]["displayListReplies"]
            self.assertEqual(first["sizes"], {36: 2, 56: 1})
            self.assertEqual(first["returnCodes"], {-308: 1})
            self.assertEqual(first["firstLongReplyLine"], 5)
            self.assertEqual(second["returnCodes"], {4: 1})
            self.assertNotIn("firstLongReplyLine", second)

    def test_firmware_providers_use_exact_mach_service_names(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "workers").mkdir()
            service = "com.apple.coreduetd.context"
            (root / "workers/73.stderr.log").write_text("\n".join(
                identity(73, "dasd", 81, 7) + [send(440) + " boot-lookup=" + service] * 2))
            (root / "workers/55.stderr.log").write_text("\n".join(identity(55, "contextstored", 92, 8)))
            (root / "phase5a.json").write_text(json.dumps(dict(services={
                "com.apple.contextstored": dict(attempts=[dict(pid=55)])})))
            folder = root / "System/Library/xpc"
            folder.mkdir(parents=True)
            (folder / "launchd.plist").write_bytes(plistlib.dumps(dict(LaunchDaemons={
                "one": dict(Label="com.apple.contextstored", MachServices={service: {}}),
                "two": dict(Label="com.apple.coreduetd", MachServices={service + ".other": True}),
                "three": dict(Label="other", MachServices={service: True})})))
            lookup, = ipc.analyze(root, sysroot=root)["firmwareLookups"]
            self.assertEqual(lookup["count"], 2)
            self.assertEqual(lookup["providers"], [dict(label="com.apple.contextstored", attemptedPids=[55]),
                                                    dict(label="other", attemptedPids=[])])

    def test_worker_diagnostics_do_not_mix_exec_versions_or_count_guest_text(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "workers").mkdir()
            lines = identity(2, "proxy", 2, 3) + ["pc=ab socketpair[135] 1 1 -> errno 4e"]
            lines += identity(2, "svc", 5, 3) + ["system child: guest abort profile not found"]
            (root / "workers/2.stderr.log").write_text("\n".join(lines))
            (root / "workers/3.stderr.log").write_text(
                "pc=a1 iopolicysys[322] 2 -> errno 2d\nsystem child: guest abort setiopolicy_np\n")
            (root / "workers/4.stderr.log").write_text("guest: system child: guest abort\n")
            groups = ipc.analyze(root)["workerDiagnostics"]
            self.assertEqual(set(groups), {"missingProfile", "ioPolicyAssertion"})
            self.assertIsNone(groups["missingProfile"][0]["lastUnsupported"])
            self.assertEqual(groups["missingProfile"][0]["version"], 5)
            self.assertEqual(groups["ioPolicyAssertion"][0]["lastUnsupported"],
                             dict(line=1, syscall="iopolicysys", errno=45))

    def test_serial_distinguishes_identical_requests_and_reverse_reply_order(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            def row(stage, seq, reply):
                src, dest = ("101/185", "58/132") if reply else ("58/132", "101/185")
                return (f"iUWPBootRoute stage={stage} seq={seq} id=40000000 from={src} to={dest} "
                        f"transit=0 size=444 reply_to={reply}\n")
            (root / "boot-routes.log").write_text(
                row("dequeue", 3, 2) + row("enqueue", 1, 0) + row("dequeue", 1, 0)
                + row("enqueue", 2, 0) + row("dequeue", 2, 0) + row("enqueue", 3, 2))
            routes = ipc.kernel_routes(root)
            self.assertNotIn("replySequences", routes[0])
            self.assertEqual(routes[1]["replySequences"], [3])
            self.assertEqual(ipc.rpc_progress(routes)[58],
                             dict(dequeuedWithoutObservedReply=1, replyDequeued=1))

    def test_rpc_timing_uses_kernel_clock_and_only_complete_replies(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "startup.stderr.log").touch()
            def exchange(seq, times):
                for index, stamp in enumerate(times):
                    stage = "dequeue" if index % 2 else "enqueue"
                    src, dest = ("58/132", "99/181") if index < 2 else ("99/181", "58/132")
                    yield (f"iUWPBootRoute stage={stage} seq={seq + index // 2} id=40000000 "
                           f"from={src} to={dest} transit=0 size=24 reply_to={seq if index >= 2 else 0} "
                           f"hops=0 carrier=0/0 host_us={stamp}\n")
            rows = [*exchange(1, [0, 20, 30, 42]), *exchange(3, [45, 44, 48, 60]),
                    *exchange(5, [61, 62, 63, 64]), *exchange(7, [71, 72, 73])]
            (root / "boot-routes.log").write_text("".join(reversed(rows)))
            report = ipc.analyze(root)
            peer, = report["rpcPeers"]
            self.assertEqual(peer["timedReplies"], 2)
            self.assertEqual(peer["slowest"], dict(sequence=1, timingUs=dict(
                requestQueue=20, service=10, replyQueue=12, total=42)))
            self.assertEqual(peer["incomplete"], [7])

    def test_rpc_peers_separate_transit_actual_reader_and_stale_audit(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "workers").mkdir()
            (root / "workers/58.stderr.log").write_text("\n".join(identity(58, "backboardd", 132, 4)))
            (root / "workers/99.stderr.log").write_text("\n".join(identity(99, "new-image", 181, 5)))
            def row(n, stage, dest, mid="40000000"):
                return (f"iUWPBootRoute stage={stage} seq={n} id={mid} from=58/132 to={dest} "
                        f"transit={int(dest == '0/0')} size=444 reply_to=0\n")
            (root / "boot-routes.log").write_text(
                row(1, "enqueue", "1/1") + row(1, "dequeue", "99/180") +
                row(2, "enqueue", "0/0").rstrip() + " hops=2 carrier=99/181\n" +
                row(3, "enqueue", "99/181", "5b91d9"))
            actual, transit = ipc.analyze(root)["rpcPeers"]
            self.assertEqual(actual["caller"]["image"], "backboardd")
            self.assertEqual(actual["peer"], dict(pid=99, version=180, image=None))
            self.assertEqual(actual["counts"], {"dequeuedWithoutObservedReply": 1})
            self.assertEqual(actual["incomplete"], [1])
            self.assertTrue(transit["inTransit"])
            self.assertEqual(transit["incomplete"], [2])
            self.assertIsNone(transit["peer"]["pid"])
        self.assertEqual(transit["carrier"], dict(pid=99, version=181, image="new-image"))

    def test_kernel_routes_use_sequence_not_order_or_destination(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "startup.stderr.log").write_text(
                "iUWPBootRoute stage=dequeue seq=7 id=5b9175 from=27/28 to=58/70 transit=0\n"
                "iUWPBootRoute stage=enqueue seq=7 id=5b9175 from=27/28 to=0/0 transit=1\n"
                "iUWPBootRoute stage=enqueue seq=8 id=5b9175 from=27/28 to=58/70 transit=0\n"
                "iUWPBootRoute stage=discard seq=8 id=5b9175 from=27/28 to=58/70 transit=0\n"
                "iUWPBootRoute stage=enqueue seq=9 id=5b9175 from=27/28 to=58/70 transit=0\n"
                "iUWPBootRoute stage=dequeue seq=9 id=5b9175 from=27/28 to=")
            first, second, third = ipc.kernel_routes(root)
            self.assertTrue(first["enqueue"]["inTransit"])
            self.assertIsNone(first["enqueue"]["pid"])
            self.assertEqual(first["dequeue"]["pid"], 58)
            self.assertEqual(second["discard"]["version"], 70)
            self.assertNotIn("dequeue", third)

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        (self.root / "workers").mkdir()
        self.sb = identity(27, "SpringBoard", 28, 125)
        self.cf = identity(103, "cfprefsd", 183, 201)

    def write(self, pid, lines):
        name = "startup.stderr.log" if pid == 1 else f"workers/{pid}.stderr.log"
        (self.root / name).write_text("\n".join(lines) + "\n", encoding="utf-8")

    def run_report(self):
        self.write(27, self.sb)
        self.write(103, self.cf)
        return ipc.analyze(self.root)

    def test_split_wait_and_two_process_chain(self):
        self.sb += [send(324), WAIT, recv("2303", 103, 201, 183, "20000000", 384)
                    + "resumed thread=1 -> 0", send(328), WAIT]
        self.cf += [recv("3803", 88, 444, 99) + recv("3803", 27, 125, 28), send(60, split=False)]
        self.write(1, [recv("2c03", 103, 201, 183, size=60)])
        result = self.run_report()
        self.assertEqual(result["springBoardCandidateChains"], [[27, 103, 1]])
        pending = result["pending"][0]
        self.assertEqual(pending["request"]["reply"], "2303")
        self.assertEqual(pending["peer"]["uniqueStage"]["port"], "3803")
        self.assertEqual(pending["peer"]["uniqueStage"]["task"], 125)
        self.assertNotIn("deliveryLine", pending["peer"]["uniqueStage"])
        self.assertEqual(pending["peer"]["priorReplyStages"], {103: 1})
        self.assertEqual(pending["peer"]["firstReply"]["size"], 384)

    def test_explicit_delivery_and_reply_translation(self):
        self.sb += [send(328), WAIT]
        self.cf += [recv("3803", 27, 125, 28),
                    "ipc=deliver port=3803 id=40000000 size=328 sender=125 reply=aa03",
                    "ipc=send port=aa03 id=20000000 size=224 kr=0"]
        pending = self.run_report()["pending"][0]
        self.assertEqual(pending["peer"]["uniqueStage"]["deliveryLine"], 4)
        self.assertEqual(pending["peer"]["translatedReplySends"][0]["line"], 5)
        self.assertEqual(pending["status"], "no_audited_reply_observed")

    def test_receive_name_destruction_and_termination_are_separate_evidence(self):
        self.sb += [send(328), WAIT]
        destroy = "pc=abc _kernelrpc_mach_port_destruct_trap[-25] 103 3803 0 500102940 -> 0"
        self.cf += [destroy, recv("3803", 27, 125, 28),
                    "ipc=deliver port=3803 id=40000000 size=328 sender=125 reply=aa03",
                    destroy.replace("3803", "aa03"), destroy.replace("-> 0", "-> 4"), destroy]
        terminate = "pc=abc terminate_with_payload[520] 1b a 8badf00d 0 0 500718c18 0 -> 0"
        self.write(22, identity(22, "runningboardd", 100, 111) +
                   [terminate, terminate.replace("-> 0", "-> errno 3")])
        report = self.run_report()
        self.assertEqual(report["terminationCalls"], [dict(callerPid=22, callerVersion=100, line=3,
                                                          targetPid=27, namespace="a", code="8badf00d")])
        pending = report["pending"][0]
        self.assertEqual(pending["peer"]["receiveNameDestructLine"], 8)
        self.assertEqual(pending["peer"]["translatedReplySends"], [])
        self.assertEqual(pending["status"], "no_audited_reply_observed")
        self.cf[-1:] = identity(103, "other", 184, 201) + [destroy]
        self.assertNotIn("receiveNameDestructLine", self.run_report()["pending"][0]["peer"])

    def test_translated_reply_deallocation_uses_local_name_after_delivery(self):
        self.sb += [send(328), WAIT]
        drop = "pc=abc _kernelrpc_mach_port_deallocate_trap[-18] 103 aa03 -> 0"
        self.cf += [drop, recv("3803", 27, 125, 28),
                    "ipc=deliver port=3803 id=40000000 size=328 sender=125 reply=aa03",
                    drop.replace("aa03", "3803"), drop.replace("-> 0", "-> 4"),
                    drop.replace("103 aa03", "203 aa03"), drop, drop]
        pending = self.run_report()["pending"][0]
        self.assertEqual(pending["peer"]["translatedReplyDeallocateLine"], 9)
        self.assertNotIn("receiveNameDestructLine", pending["peer"])
        self.assertEqual(pending["peer"]["translatedReplySends"], [])
        self.assertEqual(pending["status"], "no_audited_reply_observed")
        self.cf[-2:] = identity(103, "other", 184, 201) + [drop]
        self.assertNotIn("translatedReplyDeallocateLine", self.run_report()["pending"][0]["peer"])

    def test_same_port_and_wrong_task_or_version_do_not_match(self):
        self.sb += [send(328), WAIT]
        self.cf += [recv("3503", 125, 27, 28), recv("3503", 27, 201, 28), recv("3503", 27, 125, 27)]
        self.assertEqual(self.run_report()["pending"][0]["peer"]["candidatePids"], [])

    def test_duplicate_signature_does_not_identify_last_destination(self):
        self.sb += [send(328).replace("3503", "3b03"), send(328), WAIT]
        self.cf += [recv("3803", 27, 125, 28)]
        peer = self.run_report()["pending"][0]["peer"]
        self.assertEqual(peer["sent"], 2)
        self.assertNotIn("uniqueStage", peer)
        self.assertNotIn("peerPid", peer)

    def test_receive_without_request_and_mismatched_hint(self):
        self.sb += [send(328), WAIT.replace("3503", "4203")]
        report = self.run_report()
        self.assertEqual(report["pending"], [])
        self.assertEqual(report["processes"][0]["otherWaits"][0]["receive"], "2303")

    def test_deferred_send_and_notification_wakeup(self):
        self.sb += [send(328, split=False, queued=True)]
        self.assertEqual(self.run_report()["pending"][0]["status"], "send_pending")
        self.sb += [" ipc=send port=3503 id=40000000 size=328 kr=0", " ipc=reply-abandoned port=2303 "]
        self.assertEqual(self.run_report()["pending"][0]["status"], "notification_without_wake")
        self.sb += ["resumed thread=1 -> 0"]
        report = self.run_report()
        self.assertEqual(report["pending"], [])
        self.assertEqual(report["processes"][0]["notificationWakeSamples"][0]["wakeLine"], 6)

    def test_staged_without_wake_and_too_large(self):
        self.sb += [send(328), WAIT, recv("2303", 103, 201, 183, "20000000", 1400)]
        self.assertEqual(self.run_report()["pending"][0]["status"], "reply_staged_without_wake")
        self.sb += ["resumed thread=1 -> 10004004"]
        result = self.run_report()
        self.assertEqual(result["pending"], [])
        self.assertEqual(result["springBoard"][0]["exchanges"][0]["firstResponses"][0]["result"], "10004004")

    def test_exec_drops_old_wait_and_cli_outputs_json(self):
        self.write(27, identity(27, "xpcproxy", 20, 125) + [send(328), WAIT] + self.sb)
        out = subprocess.check_output([sys.executable, "-B", ipc.__file__, str(self.root)])
        report = json.loads(out)
        self.assertEqual(report["pending"], [])
        self.assertEqual(report["springBoard"][0]["pid"], 27)

    def reference_fixture(self):
        ref = self.root / "reference"
        (ref / "workers").mkdir(parents=True)
        self.write(1, ["system-init=verified kernel-parent"])
        self.write(27, self.sb + [rpc("5b9175", 24)])
        self.write(58, identity(58, "backboardd", 151, 156) + [rpc("40000191", 168)])
        for directory, pid in ((self.root, 58), (ref, 19)):
            info = {"services": {"com.apple.backboardd": {"attempts": [{"pid": pid}]}}}
            (directory / "phase5a.json").write_text(json.dumps(info), encoding="utf-8")
        (ref / "startup.stderr.log").write_text(recv("2903", 19, 117, 30, "40000191", 168), encoding="utf-8")
        sb = identity(18, "SpringBoard", 19, 116) + [
            rpc("5b9175", 24, "4503"),
            recv("2303", 19, 117, 30, "5b91d9", 60) + "resumed thread=1 -> 0"] * 2
        bb = identity(19, "backboardd", 30, 117) + [recv("17703", 18, 116, 19, "5b9175", 24)] * 2 + [
            rpc("40000191", 168, "1503"),
            recv("2303", 1, 100, 1, "20000000", 64) + "resumed thread=1 -> 0"]
        for pid, lines in ((18, sb), (19, bb)):
            (ref / "workers" / f"{pid}.stderr.log").write_text("\n".join(lines) + "\n", encoding="utf-8")
        return ref

    def test_reference_maps_role_not_pid_or_port_and_preserves_direct_report(self):
        ref = self.reference_fixture()
        direct = ipc.analyze(self.root)
        out = subprocess.check_output([sys.executable, "-B", ipc.__file__, str(self.root), "--reference", str(ref)])
        report = json.loads(out)
        self.assertEqual(report["springBoardCandidateChains"], direct["springBoardCandidateChains"])
        self.assertEqual(report["springBoardReferenceChains"], [[27, 58, 1]])
        row = report["pending"][0]
        self.assertEqual(row["peer"]["candidatePids"], [])
        self.assertEqual(row["referencePeer"]["peerPid"], 58)
        self.assertEqual(row["referencePeer"]["reference"]["peerPid"], 19)
        self.assertEqual(row["referencePeer"]["role"], "com.apple.backboardd")
        self.assertEqual(row["referencePeer"]["confidence"], "repeated")
        self.assertEqual(report["pending"][1]["referencePeer"]["confidence"], "single_sample")
        self.assertNotIn("referenceEvidence", direct)

    def test_reference_does_not_override_current_stage(self):
        ref = self.reference_fixture()
        self.write(103, self.cf + [recv("5903", 27, 125, 28, "5b9175", 24)])
        report = ipc.analyze(self.root, ref)
        self.assertEqual(report["springBoardCandidateChains"], [[27, 103]])
        self.assertNotIn("referencePeer", report["pending"][0])

    def test_reference_requires_exact_sender_path_and_unambiguous_peer(self):
        ref = self.reference_fixture()
        self.write(27, [s.replace("/usr/bin/", "/other/") for s in self.sb] + [rpc("5b9175", 24)])
        self.assertEqual(ipc.analyze(self.root, ref)["springBoardReferenceChains"], [])
        self.write(27, self.sb + [rpc("5b9175", 24)])
        self.write(59, identity(59, "backboardd", 152, 157))
        (self.root / "phase5a.json").unlink()
        (ref / "phase5a.json").unlink()
        self.assertEqual(ipc.analyze(self.root, ref)["springBoardReferenceChains"], [])

    def test_reference_rejects_nonmatching_stage_and_bad_wake(self):
        ref = self.reference_fixture()
        log = ref / "workers/18.stderr.log"
        original = log.read_text(encoding="utf-8")
        for text in (original.replace("thread=1 -> 0", "thread=1 -> 10004004", 1),
                     original.replace("audit-pid=19 ", "audit-pid=18 ", 1),
                     original.replace("sender=117 ", "sender=999 ", 1)):
            log.write_text(text, encoding="utf-8")
            self.assertNotIn("referencePeer", ipc.analyze(self.root, ref)["pending"][0])
        log.write_text(original, encoding="utf-8")
        log = ref / "workers/19.stderr.log"
        log.write_text(log.read_text(encoding="utf-8").replace("audit-version=19", "audit-version=18", 1),
                       encoding="utf-8")
        self.assertNotIn("referencePeer", ipc.analyze(self.root, ref)["pending"][0])


if __name__ == "__main__":
    unittest.main()
