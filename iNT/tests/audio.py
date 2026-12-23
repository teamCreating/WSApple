"""Exercise the application PCM path on a Windows machine with a playback endpoint."""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

from ipa import BUILD, HOST


class Audio(unittest.TestCase):
    def test_remoteio(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name in ("home", "Runtime", "App"):
                (root / name).mkdir()
            shutil.copyfile(BUILD / "Runtime/iUWPUIKit.dylib", root / "Runtime/iUWPUIKit.dylib")
            shutil.copyfile(BUILD / "remoteio", root / "App/remoteio")
            for signal in (False, True):
                with self.subTest(signal=signal):
                    p = subprocess.run([args.host, "--sysroot", args.sysroot, "--home", root / "home",
                                        "--bundle-id", "org.iuwp.remoteio", "--uikit-runtime", root / "Runtime",
                                        "--display", "320x480", "--window", "--trace", "--guest-env",
                                        f"IUWP_TEST_AUDIO_SIGNAL={int(signal)}", root / "App/remoteio"],
                                       capture_output=True, timeout=25)
                    self.assertEqual(p.returncode, 0, (p.stdout, p.stderr[-1500:]))
                    result = re.search(rb"stopped callbacks=(\d+) submitted=(\d+) nonzero=(\d+) error=0", p.stderr)
                    self.assertIsNotNone(result, p.stderr[-1500:])
                    calls, frames, nonzero = map(int, result.groups())
                    self.assertGreater(calls, 0)
                    self.assertIn(f"RemoteIO rendered frames={frames}".encode(), p.stdout)
                    self.assertEqual(bool(nonzero), signal)
                    self.assertIn(f"audio WASAPI submitted={frames} ".encode(), p.stderr)
                    if signal:
                        self.assertGreaterEqual(frames, 9600)
                        self.assertGreater(nonzero, frames * .9)
                        self.assertRegex(p.stderr, rb"position=[1-9]\d* clock_status=0\b")
                    print(result[0].decode())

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
