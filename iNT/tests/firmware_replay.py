"""Reproduce read-only absolute path queries from phase5a evidence, one Files per log.

Usage: firmware_replay.py RUN SYSROOT COMPLETED_DATA REPLAY_EXE OUTPUT.tsv
Use an offline snapshot. This measures host operations and not guest syscall latency.
"""
from collections import defaultdict
from pathlib import Path
import re
import subprocess
import sys

CALL = re.compile(rb"^pc=\w+ (open(?:_nocancel)?|access|stat64|lstat64|getattrlist)\[\d+\] "
                  rb"\w+ (\w+).*? path=(/[^\t\r\n]*) -> (?:errno )?\w+$")


def workload(run):
    for log in [run / "startup.stderr.log", *sorted((run / "workers").glob("*.stderr.log"))]:
        first = True
        with log.open("rb") as stream:
            for line in stream:
                if b" path=/" not in line or not (match := CALL.match(line.rstrip())):
                    continue
                op, arg, path = match.groups()
                if b" path=" in path or any(path.startswith(prefix) for prefix in
                                           (b"/dev/", b"/Runtime/", b"/App/", b"/Data/")):
                    continue
                flags, probe = 0, 1
                if op.startswith(b"open"):
                    mode = int(arg, 16)
                    if mode & (3 | 0x200 | 0x400 | 0x8000):  # writes, create, truncate, event-only
                        continue
                    flags = mode & 0x100000
                if op == b"getattrlist":
                    attrs = re.search(rb" attrs=(\w+)/0/", line)
                    if not attrs:
                        continue
                    probe = int(bool(int(attrs[1], 16) & 0x220000))
                if first:
                    yield b"worker\n"
                    first = False
                yield b"%s %d %d %s\n" % (op, flags, probe, path)


def summary(output):
    rows = defaultdict(lambda: [0, set(), 0, 0])
    hot = defaultdict(lambda: [0, 0])
    with output.open("rb") as stream:
        for line in stream:
            volume, op, name, cycles, ns, result = line.rstrip().split(b"\t")
            row = rows[volume, op]
            row[0] += 1
            row[1].add(name)
            row[2] += int(cycles)
            row[3] += int(ns)
            path = hot[volume, op, name]
            path[0] += 1
            path[1] += int(cycles)
    if not rows:
        raise ValueError("No replayable calls")
    print("volume op calls unique repeat% cycles ms")
    for (volume, op), (count, names, cycles, ns) in sorted(rows.items(), key=lambda x: -x[1][2]):
        print(volume.decode(), op.decode(), count, len(names),
              round(100 - 100 * len(names) / count, 2), cycles, round(ns / 1e6, 3))
    for key, (count, cycles) in sorted(hot.items(), key=lambda x: -x[1][1])[:15]:
        print(*key, count, cycles)


if __name__ == "__main__":
    run, root, data, exe, output = map(Path, sys.argv[1:])
    with output.open("xb") as out:
        subprocess.run([exe.resolve(strict=True), root, data], input=b"".join(workload(run)),
                       stdout=out, check=True)
    summary(output)
