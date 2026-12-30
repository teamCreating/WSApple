"""Exercise the application PCM path on a Windows machine with a playback endpoint."""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

from ipa import BUILD, HOST
from bridge import build_library


class Audio(unittest.TestCase):
    def test_short_player(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name in ("home", "Runtime", "App"):
                (root / name).mkdir()
            shutil.copyfile(BUILD / "Runtime/iUWPUIKit.dylib", root / "Runtime/iUWPUIKit.dylib")
            build_library("clip", ["tests/system/clip.m"],
                          [f"tests/system/{name}.tbd" for name in
                           ("libSystem", "objc", "Foundation", "CoreFoundation", "AVFAudio")],
                          executable=True, output_directory=root / "App")
            p = subprocess.run([args.host, "--sysroot", args.sysroot, "--home", root / "home",
                                "--bundle-id", "org.iuwp.clip", "--uikit-runtime", root / "Runtime",
                                "--display", "320x480", "--window", "--trace", root / "App/clip"],
                               capture_output=True, timeout=30)
            self.assertEqual(p.returncode, 0, (p.stdout, p.stderr[-1500:]))
            self.assertEqual(p.stderr.count(b"clip submitted=4800 nonzero=4800 ok=1"), 2)
            self.assertEqual(p.stderr.count(b"audio WASAPI submitted=4800 "), 2)

    def test_remoteio(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name in ("home", "Runtime", "App"):
                (root / name).mkdir()
            shutil.copyfile(BUILD / "Runtime/iUWPUIKit.dylib", root / "Runtime/iUWPUIKit.dylib")
            shutil.copyfile(BUILD / "remoteio", root / "App/remoteio")
            for mode in ("0", "1", "switch"):
                with self.subTest(mode=mode):
                    p = subprocess.run([args.host, "--sysroot", args.sysroot, "--home", root / "home",
                                        "--bundle-id", "org.iuwp.remoteio", "--uikit-runtime", root / "Runtime",
                                        "--display", "320x480", "--window", "--trace", "--guest-env",
                                        f"IUWP_TEST_AUDIO_SIGNAL={mode}", root / "App/remoteio"],
                                       capture_output=True, timeout=25)
                    self.assertEqual(p.returncode, 0, (p.stdout, p.stderr[-1500:]))
                    rates = [24000, 48000] if mode == "switch" else [48000]
                    self.assertEqual([int(n) for n in re.findall(rb"audio WASAPI rate=(\d+)", p.stderr)], rates)
                    guest = re.findall(rb"RemoteIO rendered frames=(\d+)", p.stdout)
                    results = re.findall(rb"stopped callbacks=(\d+) submitted=(\d+) nonzero=(\d+) error=0", p.stderr)
                    host = re.findall(rb"audio WASAPI submitted=(\d+) position=(\d+) clock_status=0\b", p.stderr)
                    for rows in (guest, results, host):
                        self.assertEqual(len(rows), len(rates), (p.stdout, p.stderr[-1500:]))
                    for rate, count, result, (sent, position) in zip(rates, guest, results, host):
                        calls, frames, nonzero = map(int, result)
                        self.assertGreater(calls, 0)
                        self.assertEqual(int(count), frames)
                        self.assertEqual(int(sent), frames)
                        self.assertEqual(bool(nonzero), mode != "0")
                        if mode != "0":
                            self.assertGreaterEqual(frames, 9600)
                            self.assertGreater(nonzero, frames * .9)
                            self.assertGreater(int(position), 0)
                        print(f"{rate} Hz, {calls} callbacks, {frames} frames, {nonzero} nonzero")

    def test_pcm(self):
        for low in ("0", "1"):
            with self.subTest(low_latency=low):
                self.check_pcm(low)

    def check_pcm(self, low):
        with tempfile.TemporaryDirectory() as tmp:
            p = subprocess.run([args.host, "--sysroot", args.sysroot, "--display", "320x480", "--frame",
                                Path(tmp) / "unused.bmp", "--trace", BUILD / "pcm"], capture_output=True, timeout=20,
                               env=dict(os.environ, IUWP_AUDIO_LOW_LATENCY=low))
        self.assertEqual(p.returncode, 0, (p.stdout, p.stderr[-1500:]))
        start = re.search(rb"audio WASAPI rate=(\d+) capacity=(\d+) clock_hz=(\d+)", p.stderr)
        end = re.search(rb"audio WASAPI submitted=(\d+) position=(\d+) clock_status=0\b", p.stderr)
        self.assertIsNotNone(start)
        self.assertIsNotNone(end)
        rate, capacity, frequency = map(int, start.groups())
        submitted, position = map(int, end.groups())
        self.assertGreater(capacity, 0)
        self.assertEqual(b"audio WASAPI period " in p.stderr, low == "1")
        self.assertIn(f"PCM capacity={capacity} rate={rate}".encode(), p.stdout)
        targets = re.findall(rb"\btarget=(\d+)", p.stderr)
        self.assertEqual(len(targets), 2)
        for target in targets:
            self.assertTrue(0 < int(target) <= capacity)
            if low == "0":
                self.assertEqual(int(target), capacity)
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
