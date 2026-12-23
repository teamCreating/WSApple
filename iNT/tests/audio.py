"""Exercise the application PCM path on a Windows machine with a playback endpoint."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

from ipa import BUILD, HOST


class Audio(unittest.TestCase):
    def test_pcm(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = subprocess.run([args.host, "--sysroot", args.sysroot, "--display", "320x480", "--frame",
                                Path(tmp) / "unused.bmp", "--trace", BUILD / "pcm"], capture_output=True, timeout=20)
        self.assertEqual(p.returncode, 0, (p.stdout, p.stderr[-1500:]))
        start = re.search(rb"audio WASAPI rate=(\d+) capacity=(\d+) clock_hz=(\d+)", p.stderr)
        end = re.search(rb"audio WASAPI submitted=(\d+) position=(\d+) clock_status=0\b", p.stderr)
        self.assertIsNotNone(start)
        self.assertIsNotNone(end)
        rate, capacity, frequency = map(int, start.groups())
        submitted, position = map(int, end.groups())
        self.assertGreater(capacity, 0)
        self.assertEqual(submitted, rate // 10)
        self.assertIn(f"PCM drained={submitted} ".encode(), p.stdout)
        self.assertGreaterEqual(position * rate, submitted * frequency)
        print(start[0].decode(), end[0].decode(), p.stdout.decode().strip())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sysroot", type=Path)
    parser.add_argument("--host", type=Path, default=HOST)
    args, rest = parser.parse_known_args()
    unittest.main(argv=[__file__, *rest])
