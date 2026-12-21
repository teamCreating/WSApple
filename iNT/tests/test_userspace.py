"""Regression tests for the three independently recorded boot traces."""
import unittest

from userspace import check_exchange


class ServiceExchange(unittest.TestCase):
    root = """guest-sender=17/501/501 ipc=deliver port=11 id=400000cf size=216 sender=112 reply=34
path=mach-lookup path=com.apple.system.notification_center -> 0
ipc=send port=34 id=20000000 size=116 kr=0 reply=0
"""
    client = """ipc=boot-adopt port=10 task=112
getpid[20] -> 11
boot-lookup=com.apple.system.notification_center pid=17 ipc=send port=21 id=400000cf size=216 kr=0 reply=33
ipc=send-right port=54 ipc=deliver port=33 id=20000000 size=116 sender=100 reply=0
ipc=send port=54 id=3ff size=24 kr=0 reply=32
ipc=deliver port=32 id=463 size=48 sender=122 reply=0
shm_open[266] 100 0 0 path=apple.shm.notification_center -> 4
mmap[197] 0 4000 1 40001 4 0 -> 123000
"""
    daemon = """ipc=boot-adopt port=19 task=122
posix_spawn[244] 0 path=/usr/sbin/notifyd spawn-attr=256 setexec-category=1 embedded=0 -> 0
ipc=boot-adopt port=19 task=122
getpid[20] -> 1c
ipc=receive-right port=65 ipc=deliver port=22 id=20000000 size=72 sender=100 reply=0
ipc=deliver port=65 id=3ff size=24 sender=112 reply=98
ipc=send port=98 id=463 size=48 kr=0 reply=0
"""

    def test_translated_names_and_sender_identity(self):
        proof = check_exchange(self.root, self.client, self.daemon, 17, 28, 100)
        self.assertEqual((proof["request_id"], proof["reply_id"]), (1023, 1123))

    def test_partial_or_unrelated_messages_cannot_complete_a_roundtrip(self):
        traces = dict(root=self.root, client=self.client, daemon=self.daemon)
        for source, original, wrong in [
            ("root", "guest-sender=17/", "guest-sender=18/"),
            ("root", "notification_center -> 0", "notification_center -> errno 2"),
            ("root", "ipc=send port=34", "ipc=send port=33"),
            ("client", "ipc=send-right port=54", "ipc=send-right port=53"),
            ("client", "ipc=deliver port=32", "ipc=recv port=32"),
            ("client", "sender=122", "sender=125"),
            ("client", "40001 4 0", "40001 8 0"),
            ("daemon", "ipc=receive-right port=65", "ipc=receive-right port=66"),
            ("daemon", "getpid[20] -> 1c", "getpid[20] -> 1e"),
            ("daemon", "sender=112", "sender=119"),
            ("daemon", "ipc=send port=98", "ipc=send port=99"),
            ("daemon", "id=463", "id=465"),
        ]:
            with self.subTest(source=source, change=original), self.assertRaises(ValueError):
                changed = {**traces, source: traces[source].replace(original, wrong)}
                check_exchange(**changed, client_pid=17, service_pid=28, launchd_task=100)
