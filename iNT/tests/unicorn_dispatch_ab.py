# SPDX-License-Identifier: GPL-3.0-only
"""Compare two Unicorn archives linked separately to the same indirect fixture."""
import argparse
import csv
import re
import statistics
import subprocess
from pathlib import Path

LINE = re.compile(r"op=(br|ret) targets=(\d+) conflict=([01]) trial=(\d+) thread_cycles_per_branch=(\d+\.\d+)")


def sample(exe):
    result = subprocess.run([exe, "--ring-bench"], text=True, capture_output=True, timeout=60)
    if result.returncode:
        raise RuntimeError(f"{exe}: {result.returncode} {result.stderr}")
    data = {}
    for line in result.stdout.splitlines():
        m = LINE.fullmatch(line)
        if not m:
            raise ValueError(line)
        op, n, conflict, trial, cycles = m.groups()
        values = data.setdefault((op, int(n), int(conflict)), [])
        if int(trial) != len(values) + 1 or float(cycles) <= 0:
            raise ValueError(line)
        values.append(float(cycles))
    if len(data) != 10 or any(len(series) != 7 for series in data.values()):
        raise ValueError("Incomplete branch benchmark")
    return {k: statistics.median(v) for k, v in data.items()}


def compare(a, b, pairs, output):
    changes = {}
    with output.open("x", newline="") as stream:
        out = csv.writer(stream, lineterminator="\n")
        out.writerow(["pair", "order", "op", "targets", "conflict", "cycles_a", "cycles_b"])
        for i in range(pairs):
            order = "AB" if i % 2 == 0 else "BA"
            results = {side: sample(a if side == "A" else b) for side in order}
            for key, before in results["A"].items():
                after = results["B"][key]
                out.writerow([i + 1, order, *key, before, after])
                changes.setdefault(key, []).append(after / before - 1)
            stream.flush()
    for key, values in changes.items():
        print(*key, f"{statistics.median(values):+.2%}", f"{sum(v < 0 for v in values)}/{pairs}")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("baseline", type=Path)
    cli.add_argument("candidate", type=Path)
    cli.add_argument("output", type=Path)
    cli.add_argument("--pairs", type=int, default=8)
    args = cli.parse_args()
    if args.pairs < 2 or args.pairs % 2:
        cli.error("Use an even number of pairs")
    compare(args.baseline.resolve(), args.candidate.resolve(), args.pairs, args.output)
