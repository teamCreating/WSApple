import json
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


class WaitTests(unittest.TestCase):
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


if __name__ == "__main__":
    unittest.main()
