"""Compare linked register forwarding and isolated CPU scheduling on Windows."""
import argparse
import csv
import ctypes
from collections import defaultdict
from pathlib import Path
from random import Random
from statistics import mean, median
import subprocess


def measure(folder, version, workload):
    output = subprocess.check_output([folder / (version + ".exe"), workload],
                                     text=True, timeout=60)
    lines = [s for s in output.splitlines() if "," in s]
    rows = list(csv.reader(lines))
    if len(rows) != 10 or (version == "candidate" and "forwarded_links=" not in output):
        raise RuntimeError(output)
    # Discard the first pair. Each remaining pair runs the same two jobs
    # in both orders. Serial CPU cycles exclude the event handoff.
    times = {}
    for mode in ("serial", "parallel"):
        samples = [r for r in rows if r[0] == mode and int(r[1]) > 0]
        if len(samples) != 4:
            raise RuntimeError(output)
        times[mode] = median(float(r[2]) for r in samples)
        if mode == "serial":
            times["cycles"] = median(int(r[3]) + int(r[4]) for r in samples)
    return times


def pin(cores):
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    mask = sum(1 << cpu for cpu in cores)
    if not k.SetProcessAffinityMask(ctypes.c_void_p(-1), ctypes.c_size_t(mask)):
        raise ctypes.WinError(ctypes.get_last_error())


def shared(folder, groups, cores, version, interval):
    random = Random(81519)
    delta = defaultdict(list)
    output = folder / f"p2-shared-{interval}-{version}-{cores[0]}-{cores[1]}.csv"
    with output.open("w", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(["group", "control", "pair", "reference_ms", "other_ms"])
        for group in range(groups):
            for control in random.sample(["AA", "AB"], 2):
                mode = "--control" if control == "AA" else "--measure"
                cmd = [folder / f"{version}-shared.exe", mode]
                if interval != "sparse":
                    cmd.append("--" + interval)
                result = subprocess.check_output(cmd, text=True, timeout=60)
                rows = list(csv.reader(line for line in result.splitlines() if line[:1].isdigit()))
                if [int(r[0]) for r in rows] != list(range(8)):
                    raise RuntimeError(result)
                writer.writerows([group, control, *r] for r in rows)
                # Drop one warmup of each ordering.
                delta[control].append(median(100 * (1 - float(b) / float(a))
                                             for _, a, b in rows[2:]))
            stream.flush()
    noise = sorted(map(abs, delta["AA"]))[(9 * groups - 1) // 10]
    effect = delta["AB"]
    print(f"{output.name} median wall reduction {median(effect):.2f}%, "
          f"AA absolute P90 {noise:.2f}%, faster {sum(x > 0 for x in effect)}/{groups}")


def compare(folder, groups, cores, workload):
    random = Random(43571)
    delta = defaultdict(list)
    output = folder / f"p2-{workload[2:]}-{cores[0]}-{cores[1]}.csv"
    print(output.name)
    with output.open("w", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(["cpu0", "cpu1", "group", "control", "position", "arm",
                         "archive", "serial_cycles", "serial_ms", "parallel_ms"])
        for group in range(groups):
            for control in random.sample(["AA", "AB"], 2):
                samples = [[], []]
                order = random.choice([(0, 1, 1, 0), (1, 0, 0, 1)])
                for pos, arm in enumerate(order):
                    version = "candidate" if arm and control == "AB" else "baseline"
                    t = measure(folder, version, workload)
                    samples[arm].append(t)
                    writer.writerow([*cores, group, control, pos, arm, version,
                                     t["cycles"], t["serial"], t["parallel"]])
                for metric in ("cycles", "serial", "parallel"):
                    a, b = [mean(s[metric] for s in side) for side in samples]
                    delta[control, metric].append(100 * (1 - b / a))
                if control == "AB":
                    for arm, side in enumerate(samples):
                        gain = mean(s["serial"] for s in side) / mean(s["parallel"] for s in side)
                        delta["workers", arm].append(gain)
            stream.flush()
    for metric in ("cycles", "serial", "parallel"):
        noise = sorted(map(abs, delta["AA", metric]))[(9 * groups - 1) // 10]
        effect = delta["AB", metric]
        print(f"{metric} median reduction {median(effect):.2f}%, "
              f"AA absolute P90 {noise:.2f}%, faster {sum(x > 0 for x in effect)}/{groups}")
    for arm, version in enumerate(("baseline", "candidate")):
        ratios = delta["workers", arm]
        print(f"{version} isolated pair speedup {median(ratios):.2f}x "
              f"(range {min(ratios):.2f}x to {max(ratios):.2f}x)")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("folder", type=Path)
    p.add_argument("--groups", type=int, default=12)
    p.add_argument("--cores", type=int, nargs=2, required=True)
    only = p.add_mutually_exclusive_group()
    only.add_argument("--shared-only", action="store_true")
    only.add_argument("--granularity-only", action="store_true")
    args = p.parse_args()
    if args.groups < 1 or len(set(args.cores)) != 2 or not all(0 <= c < 64 for c in args.cores):
        p.error("Choose a positive group count and two distinct CPU indices from 0 to 63.")
    pin(args.cores)
    if not args.shared_only and not args.granularity_only:
        for workload in ("--measure", "--mixed"):
            compare(args.folder.resolve(), args.groups, args.cores, workload)
    intervals = [] if args.granularity_only else ["sparse", "frequent"]
    if not args.shared_only:
        intervals.extend(["readers", "writers", "boundary", "adjacent"])
    for version in ("baseline", "candidate"):
        for interval in intervals:
            shared(args.folder.resolve(), args.groups, args.cores, version, interval)
