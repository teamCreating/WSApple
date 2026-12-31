"""Exercise optional dyld startup history with original iOS dyld and libSystem."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import unittest

BUILD = Path(__file__).resolve().parents[1] / "build"
RECORD = "IUWP_DYLD_RECORD"
WARM = "IUWP_DYLD_PREWARM"


class Startup(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix="iuwp-启动-")
        self.addCleanup(folder.cleanup)
        self.directory = Path(folder.name)

    def launch(self, mode=None, *, limit=0, guest=None, profile=False):
        env = dict(os.environ)
        for key in (RECORD, WARM, "IUWP_PROFILE_GUEST"):
            env.pop(key, None)
        if mode:
            for key in mode if isinstance(mode, tuple) else (mode,):
                env[key] = str(self.directory)
        if profile:
            env["IUWP_PROFILE_GUEST"] = "1"
        cmd = [options.host, "--network", "off", "--sysroot", options.sysroot]
        if limit:
            cmd += ["--instruction-limit", str(limit)]
        p = subprocess.run([*cmd, guest or options.guest], env=env, capture_output=True, timeout=25)
        if limit:
            self.assertEqual((p.returncode, p.stdout), (125, b""), p.stderr[-1000:])
            self.assertIn(b"guest exceeded execution budget", p.stderr)
        else:
            self.assertEqual((p.returncode, p.stdout), (0, b"dispatch ok\n"), p.stderr[-1000:])
        return p.stderr

    def record(self):
        info = self.launch(RECORD)
        self.assertRegex(info, rb"dyld-startup recorded=[1-9]\d*")
        path, = self.directory.glob("dyld-v1-*.bin")
        return path

    def test_fresh_process(self):
        self.assertNotIn(b"dyld-startup", self.launch())
        self.assertNotIn(b"dyld-startup", self.launch((RECORD, WARM)))
        self.assertIn(b"candidates=0 prepared=0", self.launch(WARM))
        self.record()
        # Cancellation can race every request. Never require a particular
        # number of requests per run or delay execution to complete them.
        total = 0
        for _ in range(4):
            info = self.launch(WARM)
            match = re.search(rb"candidates=(\d+) prepared=(\d+)", info)
            self.assertIsNotNone(match, info[-1000:])
            count, ready = map(int, match.groups())
            self.assertGreater(count, 0)
            self.assertLessEqual(ready, count)
            total += ready
        print(f"Prepared {total} dyld blocks in four fresh processes")
        if options.require_prewarm:
            self.assertGreater(total, 0)
        self.launch(WARM, profile=True)
        self.launch(limit=1000)
        self.launch(WARM, limit=1000, profile=True)

    def test_firmware_image(self):
        if not options.system_binary:
            self.skipTest("supply --system-binary to test an isolated firmware image")
        for image in options.system_binary:
            with self.subTest(image=image):
                info = self.launch(RECORD, guest=image, limit=1_000_000)
                self.assertRegex(info, rb"dyld-startup recorded=[1-9]\d*")
                info = self.launch(WARM, guest=image, limit=1_000_000)
                self.assertRegex(info, rb"dyld-startup candidates=[1-9]\d* prepared=\d+")
                print(image.name, re.search(rb"dyld-startup.*", info)[0].decode())

    def test_invalid_profile(self):
        path = self.record()
        data = path.read_bytes()
        self.assertEqual(hashlib.sha256(data[:-32]).digest(), data[-32:])
        for broken in (data[:-1], data + b"x", bytes(len(data))):
            path.write_bytes(broken)
            self.assertIn(b"candidates=0 prepared=0", self.launch(WARM))
        # Recompute the checksum to exercise identity and offset validation.
        first, = struct.unpack_from("<I", data, 52)
        for start, value in ((0, 0), (32, 0), (48, 0xffffffff), (52, 1), (52, 0xfffffffc), (56, first)):
            payload = bytearray(data[:-32])
            if start < 48:
                payload[start] ^= 1
            else:
                struct.pack_into("<I", payload, start, value)
            path.write_bytes(payload + hashlib.sha256(payload).digest())
            self.assertIn(b"candidates=0 prepared=0", self.launch(WARM))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sysroot", type=Path)
    parser.add_argument("--host", type=Path, default=BUILD / "iuwp.exe")
    parser.add_argument("--guest", type=Path, default=BUILD / "dispatch")
    parser.add_argument("--system-binary", type=Path, action="append")
    parser.add_argument("--require-prewarm", action="store_true",
                        help="also require at least one request to beat host setup")
    options, remaining = parser.parse_known_args()
    unittest.main(argv=[sys.argv[0], *remaining])
