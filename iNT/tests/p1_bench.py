# SPDX-License-Identifier: GPL-3.0-or-later
"""Run paired P1 microbenchmarks. Run from the directory containing build/hello.

Use the same native_memory.cpp fixture for both native binaries. The index
and SVC fixtures alternate both implementations inside one executable.
"""
import argparse
import csv
import subprocess
from collections import defaultdict
from pathlib import Path
from statistics import median


def run(exe, arg):
    return subprocess.check_output([exe.resolve(strict=True), arg], text=True).splitlines()


def native(before, after, pairs):
    expected = {
        "advice": {"1", "9", "2204"},
        "copies": {"time", "time_ticks", "rlimit", "sigmask", "cross_page"},
        "protect": {f"{api}/{pages}/{change}" for api in ("bsd", "mach")
                    for pages in (1, 9, 225) for change in (0, 1)},
    }
    for suite, cases in expected.items():
        for pair in range(pairs):
            for side in (pair % 2, 1 - pair % 2):
                lines = run((before, after)[side], "--bench-" + suite)
                seen = set()
                for *parts, count, cycles in csv.reader(lines):
                    name = "/".join(parts)
                    if name in seen:
                        raise ValueError(f"duplicate {suite} case {name}")
                    seen.add(name)
                    yield suite, name, pair, side, int(count), None, int(cycles)
                if seen != cases:
                    raise ValueError(f"{suite} case mismatch: {seen ^ cases}")


def svc(exe, suite, cases):
    seen = set()
    for name, pair, side, count, budget, cycles in csv.reader(run(exe, "--bench")):
        pair, side, count, budget = map(int, (pair, side, count, budget))
        if count != 4096 or (budget & 0xffff) != count * 4:
            raise ValueError(f"unexpected SVC workload: {count}, {budget}")
        seen.add((name, pair))
        yield suite, name, pair, side, count, budget, int(cycles)
    if seen != {(case, i) for case in cases for i in range(24)}:
        raise ValueError(f"incomplete or unexpected {suite} cases")


def firmware(exe, root):
    lines = run(exe, root.resolve(strict=True))
    if len(lines) != 33:
        raise ValueError("expected publication followed by 16 pairs")
    for i, line in enumerate(lines):
        pair, side, layout, index, hot, layout_us, index_us = map(int, line.split())
        if pair != (i - 1) // 2 or (i == 0 and side != 1):
            raise ValueError(f"unexpected firmware sample: {line}")
        for name, calls, cycles in (("layout", 1, layout), ("index", 1, index), ("lookup", 20000, hot)):
            yield "dyld", name, pair, side, calls, None, cycles
        for name, us in (("layout_us", layout_us), ("index_us", index_us)):
            yield "dyld", name, pair, side, 1, None, us


def samples(args):
    yield from firmware(args.index, args.sysroot)
    yield from svc(args.svc, "svc", ("5", "75", "220", "-29", "-31", "-3", "-4"))
    yield from svc(args.result, "result", ("success", "error", "double", "mixed"))
    yield from native(args.reference, args.candidate, args.pairs)


HEADER = ("suite", "case", "pair", "side", "calls", "budget", "total")


def summarize(rows):
    # Each pair must contain exactly the same work, in the recorded order.
    pairs = defaultdict(list)
    for suite, name, pair, side, calls, budget, total in rows:
        if total <= 0 or calls <= 0:
            raise ValueError(f"invalid timing for {suite}/{name}")
        pairs[suite, name, pair].append((side, calls, budget, total))

    groups = defaultdict(list)
    for (suite, name, pair), values in sorted(pairs.items()):
        if suite == "dyld" and pair == -1:
            if len(values) != 1 or values[0][0] != 1:
                raise ValueError("unexpected publication sample")
            print(f"publication {name} total={values[0][3]}")
            continue
        if [v[0] for v in values] != [pair % 2, 1 - pair % 2]:
            raise ValueError(f"missing, duplicate or misordered pair: {suite}/{name}/{pair}")
        a, b = sorted(values)
        if a[1:3] != b[1:3]:
            raise ValueError(f"unequal workload: {suite}/{name}/{pair}")
        groups[suite, name].append((a[3] / a[1], b[3] / b[1]))

    print("suite case A/work B/work paired_reduction wins AB_reduction BA_reduction")
    for (suite, name), values in groups.items():
        a, b = zip(*values)
        gain = [1 - y / x for x, y in values]
        print(suite, name, f"{median(a):.2f}", f"{median(b):.2f}", f"{median(gain):.2%}",
              f"{sum(x > 0 for x in gain)}/{len(gain)}",
              f"{median(gain[::2]):.2%}", f"{median(gain[1::2]):.2%}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for flag in ("reference", "candidate", "index", "sysroot", "svc", "result", "output"):
        parser.add_argument("--" + flag, type=Path, required=True)
    parser.add_argument("--pairs", type=int, default=24, help="even number of native pairs")
    args = parser.parse_args()
    if args.pairs < 2 or args.pairs % 2:
        parser.error("use a positive even number of native pairs")
    if args.reference.samefile(args.candidate):
        parser.error("the two native executables must be distinct")
    if args.output.exists():
        parser.error("choose a new output file")
    rows = list(samples(args))
    summarize(rows)
    with args.output.open("x", newline="", encoding="utf-8") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow(HEADER)
        writer.writerows(rows)


if __name__ == "__main__":
    main()
