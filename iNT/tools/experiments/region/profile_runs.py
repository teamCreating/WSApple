# SPDX-License-Identifier: GPL-3.0-only
"""Record P0 phase counters on a fresh launch and two instances of an action."""
import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from time import perf_counter_ns

from PIL import Image

HERE = Path(__file__).resolve().parent
ORDERS = ("URW", "RWU", "WUR")
WITH_BASELINE = ("UBWR", "BRUW", "RWBU", "WURB")


def orders(markers_only, baseline=False, memory_pair=False):
    if memory_pair:
        if baseline or not markers_only:
            raise ValueError("The memory pair requires guest markers and exactly two hosts")
        return ("MR", "RM", "RM", "MR")
    schedule = WITH_BASELINE if baseline else ORDERS
    return tuple(row[::-1] for row in schedule) if markers_only else schedule


def verify_inputs(inputs, cases):
    for case in cases:
        with (inputs / case["archive"]).open("rb") as stream:
            if "sha256" in case and hashlib.file_digest(stream, "sha256").hexdigest() != case["sha256"]:
                raise ValueError(f"Unexpected archive digest for {case['name']}")


def record(args, case, host, target):
    env = os.environ.copy()
    for key in ("IUWP_PROFILE_FRAMES", "IUWP_PROFILE_TRANSLATION", "IUWP_PROFILE_DISPATCH",
                "IUWP_PROFILE_GUEST", "IUWP_REGION_CACHE", "IUWP_REGION_STATS"):
        env.pop(key, None)
    if args.markers_only:
        env.pop("IUWP_PROFILE_PHASES", None)
    else:
        env["IUWP_PROFILE_PHASES"] = "1"
    with tempfile.TemporaryDirectory() as folder:
        cli = [sys.executable, "-B", args.launcher, "--library", Path(folder) / "apps"]
        ipa = args.inputs / case["archive"]
        install = subprocess.run([*cli, "install", "--expected-id", case["bundle"], ipa],
                                 capture_output=True, check=True, timeout=90)
        if install.stdout.decode().strip() != case["bundle"]:
            raise ValueError("Unexpected installed bundle")
        bmp = Path(folder) / "last.bmp"
        cmd = [*cli, "run", "--host", host, "--network", "off", "--timeout-ms", "120000",
               "--instruction-limit", "10000000000", "--uikit", "--sysroot", args.sysroot,
               "--no-notifyd", "--no-pasteboard", "--display", case["display"], "--frame", bmp,
               "--guest-env", "IUWP_FRAME_TIMING=1"]
        taps = case["action"] + case["reset"] + case["action"]
        for tap in taps:
            cmd += ["--tap", tap]
        start = perf_counter_ns()
        result = subprocess.run([*cmd, case["bundle"]], env=env, capture_output=True, timeout=150)
        elapsed = perf_counter_ns() - start
        target.write_bytes(result.stderr)
        if result.returncode or result.stdout != case["stdout"].encode():
            raise RuntimeError(f"Unexpected exit or stdout, see {target}")
        with Image.open(bmp) as frame:
            digest = hashlib.sha256(frame.convert("RGB").tobytes()).hexdigest()
            if frame.size != tuple(map(int, case["display"].split("x"))) or digest != case["rgb"]:
                raise ValueError(f"Unexpected final pixels {digest}, see {target}")
        if args.markers_only:
            count = sum(line.startswith(b"iUWPFrame ") and line.endswith(b" submit")
                        for line in result.stderr.splitlines())
        else:
            count = sum(line.startswith(b"iNTPhase submit ") for line in result.stderr.splitlines())
        if count != 1 + len(taps):
            raise ValueError(f"Expected a launch and one submission per tap, got {count}, see {target}")
        return elapsed, count, digest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for field in ("region", "sysroot", "inputs", "output"):
        parser.add_argument("--" + field, type=Path, required=True)
    parser.add_argument("--unicorn", type=Path)
    parser.add_argument("--wsm", type=Path)
    parser.add_argument("--launcher", type=Path, default=HERE.parents[1] / "ipa.py")
    parser.add_argument("--cases", type=Path, default=HERE / "phase_cases.json")
    parser.add_argument("--baseline-region", type=Path, help="also measure a previous X1 build as B")
    parser.add_argument("--memory-only", type=Path,
                        help="pair a memory-only control M with R using --markers-only")
    parser.add_argument("--markers-only", action="store_true",
                        help="reverse host order and keep only the UIKit guest clock")
    args = parser.parse_args()
    if args.memory_only:
        if not args.markers_only or args.unicorn or args.wsm or args.baseline_region:
            parser.error("--memory-only requires --markers-only and --region as the only other host")
        paths = {"M": args.memory_only, "R": args.region}
    else:
        if not args.unicorn or not args.wsm:
            parser.error("provide --unicorn and --wsm for the multi-engine schedule")
        paths = {"U": args.unicorn, "R": args.region, "W": args.wsm}
        if args.baseline_region:
            paths["B"] = args.baseline_region
    hosts = {key: path.resolve(strict=True) for key, path in paths.items()}
    if len(set(hosts.values())) != len(hosts):
        parser.error("use distinct hosts")
    cases = json.loads(args.cases.read_text(encoding="utf-8"))
    verify_inputs(args.inputs, cases)
    args.output.mkdir(parents=True, exist_ok=True)
    with (args.output / "runs.csv").open("x", newline="", encoding="utf-8") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow(["case", "round", "position", "host", "elapsed_ns", "submits", "rgb_sha256"])
        for group, order in enumerate(orders(args.markers_only, "B" in hosts, "M" in hosts), 1):
            for index, case in enumerate(cases):
                for pos, key in enumerate(order, 1):
                    target = args.output / f"{index}-{group}-{key}.log"
                    row = record(args, case, hosts[key], target)
                    writer.writerow([case["name"], group, pos, key, *row])
                    stream.flush()
                    print(case["name"], group, key, row[:2], flush=True)


if __name__ == "__main__":
    main()
