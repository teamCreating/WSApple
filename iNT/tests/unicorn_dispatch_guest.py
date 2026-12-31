# SPDX-License-Identifier: GPL-3.0-only
"""Compare x64 dispatch on single-process iOS guests, including headless UIKit."""
import argparse
import csv
import ctypes
import os
from pathlib import Path
import statistics
import subprocess
import sys
import tempfile
import time

GUESTS = {
    "foundation": (["Straße 你好"], "STRASSE 你好\n".encode()),
    "dispatch": ([], b"dispatch ok\n"),
    "system": (["你好"], "IUWPProbe 42 /Data 你好\n".encode()),
    "taplamp": ([], b"TapLamp: scene connected (OFF)\nTapLamp: touchUpInside -> ON\n"),
}
COUNTERS = [f"{op}_{metric}" for op in ("generic", "br", "blr", "ret")
            for metric in ("fast", "fallback", "exit")] + ["lookups", "misses", "links"]


def tap_command(host, guests, sysroot, root):
    # Stage the same local UIKit fixture as tests/firmware.py outside the timer.
    previous = sys.path[:]
    try:
        sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
        import ipa
    finally:
        sys.path[:] = previous
    library = root / "apps"
    identifier = "org.ioswine.fixture.taplamp"
    if ipa.install(library, guests / "TapLamp.ipa", expected_id=identifier):
        raise RuntimeError("TapLamp install failed")
    location = ipa.location(library, identifier)
    record, bundle = ipa.installation(location, identifier)
    runtime = root / "Runtime"
    runtime.mkdir()
    ipa.stage_uikit(bundle, runtime)
    return [host, "--network", "off", "--bundle-id", identifier, "--sysroot", sysroot,
            "--home", ipa.prepare_data(location), "--uikit-runtime", runtime,
            "--display", "320x480", "--frame", root / "frame.bmp", "--tap", "0.5,0.5",
            "--timeout-ms", "45000", bundle / record["executable"]]


def sample(host, guests, sysroot, case, profile):
    args, expected = GUESTS[case]
    env = os.environ.copy()
    for key in ("IUWP_PROFILE_FRAMES", "IUWP_PROFILE_TRANSLATION", "IUWP_PROFILE_DISPATCH"):
        env.pop(key, None)
    if profile:
        env["IUWP_PROFILE_DISPATCH"] = "1"
    with tempfile.TemporaryDirectory() as home:
        cmd = [host, "--sysroot", sysroot, "--home", home, "--timeout-ms", "45000",
               guests / case, *args]
        if case == "taplamp":
            cmd = tap_command(host, guests, sysroot, Path(home))
        start = time.perf_counter_ns()
        with subprocess.Popen(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as p:
            try:
                stdout, stderr = p.communicate(timeout=60)
            except subprocess.TimeoutExpired:
                p.kill()
                p.communicate()
                raise
            wall = time.perf_counter_ns() - start
            times = [ctypes.c_ulonglong() for _ in range(4)]
            if not ctypes.windll.kernel32.GetProcessTimes(
                    ctypes.c_void_p(p._handle), *(ctypes.byref(t) for t in times)):
                raise ctypes.WinError()
            cpu = (times[2].value + times[3].value) / 10000
        fields = stderr.split()
        valid = (len(fields) == 16 and fields[0] == b"guest-dispatch"
                 and all(v.isdigit() for v in fields[1:]) and int(fields[13]) > 0)
        if p.returncode or stdout != expected or (not valid if profile else bool(stderr)):
            raise ValueError((case, host, p.returncode, stdout, stderr[:500]))
        if case == "taplamp":
            from PIL import Image
            with Image.open(Path(home) / "frame.bmp", formats=["BMP"]) as image:
                if image.size != (320, 480) or image.getpixel((80, 120)) != (255, 255, 0):
                    raise ValueError("Expected the lit lamp")
        return [round(wall / 1e6, 3), round(cpu, 3),
                *(map(int, fields[1:]) if profile else [""] * len(COUNTERS))]


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    for key in ("baseline", "candidate", "guests", "sysroot", "output"):
        cli.add_argument(key, type=Path)
    cli.add_argument("--cases", choices=GUESTS, nargs="+", default=list(GUESTS))
    cli.add_argument("--pairs", type=int, default=6)
    cli.add_argument("--profiles", type=int, default=2)
    args = cli.parse_args()
    if any(n < 2 or n % 2 for n in (args.pairs, args.profiles)):
        cli.error("Use even counts of at least two pairs")
    hosts = {"A": args.baseline.resolve(), "B": args.candidate.resolve()}
    with args.output.open("x", newline="") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow(["guest", "phase", "pair", "order", "side", "wall_ms", "cpu_ms", *COUNTERS])
        for case in args.cases:
            for profile, pairs in ((True, args.profiles), (False, args.pairs)):
                phase = "profile" if profile else "timing"
                ratios = []
                for i in range(pairs):
                    order = "BA" if i % 2 else "AB"
                    runs = {}
                    for side in order:
                        row = sample(hosts[side], args.guests, args.sysroot, case, profile)
                        writer.writerow([case, phase, i+1, order, side, *row])
                        stream.flush()
                        runs[side] = sum(row[3:14:3]) if profile else row[0]
                    ratios.append(runs["B"] / runs["A"] - 1)
                print(case, "fallback" if profile else "wall_ms",
                      f"{statistics.median(ratios):+.2%}", sum(r < 0 for r in ratios), "/", pairs,
                      flush=True)


if __name__ == "__main__":
    main()
