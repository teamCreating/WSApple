# SPDX-License-Identifier: GPL-3.0-only
"""Paired ARM64 guest measurements for the x64 iNT hosts. No System Mode boot."""
import argparse
import csv
import hashlib
from pathlib import Path
import struct
from string import ascii_uppercase
import subprocess
import sys
import tempfile
from time import perf_counter_ns

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build"
MILLION = 1_000_000
LIMITS = ["--network", "off", "--timeout-ms", "90000", "--instruction-limit", "4000000000"]


def measure(command, expected=None):
    start = perf_counter_ns()
    result = subprocess.run(command, capture_output=True, timeout=120)
    elapsed = (perf_counter_ns() - start) / MILLION
    if result.returncode or result.stderr or (expected is not None and result.stdout != expected):
        raise RuntimeError(f"{command[0]} exit={result.returncode}, stdout={result.stdout[:200]!r}, "
                           f"stderr={result.stderr[:500]!r}")
    return elapsed, result.stdout


def kernels(host, guest):
    names = ("blocks_first", "blocks_again", "integer", "indirect", "rw_load", "ro_load",
             "stack_load", "widening", "fma_clear", "fma_ixc", "getpid")
    _, raw = measure([host, *LIMITS, guest])
    frequency, *ticks = struct.unpack(f"<{1 + len(names)}Q", raw)
    if not frequency or not all(0 < t < 90 * frequency for t in ticks):
        raise ValueError("Invalid guest timer")
    return zip(names, (1000 * t / frequency for t in ticks), strict=True)


def application(host, sysroot, case):
    with tempfile.TemporaryDirectory() as folder:
        if case == "foundation":
            elapsed, _ = measure([host, *LIMITS, "--sysroot", sysroot, "--home", folder,
                                  BUILD / case, "Straße 你好"], "STRASSE 你好\n".encode())
            return elapsed, ""
        from PIL import Image

        cli = [sys.executable, "-B", ROOT / "tools/ipa.py", "--library", Path(folder) / "apps"]
        app = "org.ioswine.fixture.taplamp"
        subprocess.run([*cli, "install", BUILD / "TapLamp.ipa"], capture_output=True, check=True, timeout=60)
        frame = Path(folder) / "lamp.bmp"
        elapsed, _ = measure([*cli, "run", "--host", host, *LIMITS, "--uikit", "--sysroot", sysroot,
                              "--no-notifyd", "--no-pasteboard", "--display", "360x780",
                              "--frame", frame, "--tap", "0.5,0.5", app],
                             b"TapLamp: scene connected (OFF)\nTapLamp: touchUpInside -> ON\n")
        with Image.open(frame) as image:
            rgb = image.convert("RGB")
        if rgb.size != (360, 780) or rgb.getpixel((90, 195)) != (255, 255, 0):
            raise ValueError("Unexpected TapLamp frame")
        return elapsed, hashlib.sha256(rgb.tobytes()).hexdigest()


def launch_order(n):
    if n == 2:
        return "ABBA"
    if n == 3:
        return "".join(("ABC", "CBA", "BAC", "CAB", "BCA", "ACB"))
    # Williams design. Each host occupies each position once, and each
    # ordered pair of distinct hosts occurs once within the rows (even n).
    if not 4 <= n <= len(ascii_uppercase) or n % 2:
        raise ValueError("use two, three, or an even number of hosts up to 26")
    row = [0] + [(i + 1) // 2 if i % 2 else n - i // 2 for i in range(1, n)]
    return "".join(ascii_uppercase[(index + shift) % n] for shift in range(n) for index in row)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--control", type=Path, default=BUILD / "iuwp.exe")
    parser.add_argument("--probe", type=Path, default=ROOT / ".cache/wsm-probe/probe.exe")
    parser.add_argument("--variant", type=Path, action="append", default=[],
                        help="append an additional host, labeled C, D, ... in argument order")
    parser.add_argument("--sysroot", type=Path)
    parser.add_argument("--kernels", type=Path)
    parser.add_argument("--blocks", type=int, default=1, help="repeats of the full balanced schedule")
    args = parser.parse_args()
    if args.blocks < 1 or not (args.sysroot or args.kernels):
        parser.error("select --sysroot or --kernels and at least one block")
    paths = [args.control, args.probe, *args.variant]
    try:
        order = launch_order(len(paths))
    except ValueError as error:
        parser.error(str(error))
    hosts = {ascii_uppercase[i]: path.resolve(strict=True) for i, path in enumerate(paths)}
    if len(set(hosts.values())) != len(hosts):
        parser.error("select different hosts")
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(["case", "run", "host", "ms", "rgb_sha256"])
    cases = ["kernels"] if args.kernels else []
    if args.sysroot:
        cases.extend(["foundation", "taplamp"])
    for case in cases:
        reference = None
        for run, key in enumerate(order * args.blocks, 1):
            host = hosts[key]
            if case == "kernels":
                for name, elapsed in kernels(host, args.kernels):
                    writer.writerow([name, run, key, f"{elapsed:.6f}", ""])
            else:
                elapsed, digest = application(host, args.sysroot, case)
                if reference is not None and digest != reference:
                    raise ValueError("RGB mismatch")
                reference = digest
                writer.writerow([case, run, key, f"{elapsed:.6f}", digest])
            sys.stdout.flush()


if __name__ == "__main__":
    main()
