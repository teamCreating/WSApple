# SPDX-License-Identifier: GPL-3.0-only
"""Exercise user-bound X1 native code records in separate host processes."""
from concurrent.futures import ThreadPoolExecutor
import argparse
import csv
from itertools import permutations
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def probe(exe, directory, shape="dispatch", profile=False, samples=None):
    env = os.environ.copy()
    env.pop("IUWP_REGION_STATS", None)
    env.pop("IUWP_REGION_CACHE", None)
    if directory is not None:
        env["IUWP_REGION_CACHE"] = str(directory)
    if profile:
        env["IUWP_REGION_STATS"] = "1"
    child = subprocess.run([exe, shape], capture_output=True, timeout=30, env=env)
    if child.returncode:
        raise RuntimeError(child.stderr.decode(errors="replace"))
    *metrics, elapsed = child.stdout.split()
    if samples is not None:
        samples.append(float(elapsed))
    return tuple(map(int, metrics))


def expect(got, wanted):
    if got != wanted:
        raise ValueError(f"generated/loaded/saved/rejected {got}, expected {wanted}")


def check(exe, directory, rounds):
    cold, warm, repair = (1, 0, 1, 0), (0, 1, 0, 0), (1, 0, 1, 1)
    expect(probe(exe, None), (1, 0, 0, 0))
    expect(probe(exe, directory / "missing"), (1, 0, 0, 0))
    expect(probe(exe, directory), cold)
    first, = directory.glob("*.bin")
    expect(probe(exe, directory), warm)
    # The same instructions with counters must not replay an uninstrumented body.
    expect(probe(exe, directory, profile=True), cold)
    expect(probe(exe, directory, profile=True), warm)
    originals = set(directory.glob("*.bin"))
    expect(probe(exe, directory, "alternate"), cold)
    second, = set(directory.glob("*.bin")) - originals
    expect(probe(exe, directory, "alternate"), warm)
    # A well-formed DPAPI envelope from a different guest register assignment
    # must fail the inner key check, even if the file is deliberately renamed.
    original = first.read_bytes()
    damaged = bytearray(original)
    damaged[len(damaged) // 2] ^= 1
    for bad in (second.read_bytes(), damaged, original[:32], bytes(4097)):
        first.write_bytes(bad)
        expect(probe(exe, directory), repair)
        expect(probe(exe, directory), warm)

    # A reader without delete sharing can outlast the bounded retries.
    # The guest must still run, leaving the old record and no temp file.
    first.write_bytes(damaged)
    with first.open("rb") as held:
        expect(probe(exe, directory), (1, 0, 0, 1))
        if held.read() != damaged:
            raise ValueError("A conflicting cache record changed")
    expect(probe(exe, directory), repair)
    expect(probe(exe, directory), warm)
    with ThreadPoolExecutor(max_workers=4) as pool:
        for index in range(rounds):
            concurrent = directory / str(index)
            concurrent.mkdir()
            results = list(pool.map(lambda _: probe(exe, concurrent), range(4)))
            if cold not in results or any(result not in (cold, warm) for result in results):
                raise ValueError(f"Concurrent publishers returned {results}")
            expect(probe(exe, concurrent), warm)
            if len(list(concurrent.glob("*.bin"))) != 1:
                raise ValueError("Expected exactly one published record")
    if list(directory.rglob("*.tmp")):
        raise ValueError("Unpublished cache files remain")


def measure(exe, directory):
    warm = directory / "warm"
    warm.mkdir()
    expect(probe(exe, warm), (1, 0, 1, 0))
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(["round", "position", "mode", "microseconds"])
    for group, order in enumerate(permutations(("off", "save", "load")), 1):
        cold = directory / str(group)
        cold.mkdir()
        settings = {"off": (None, (1, 0, 0, 0)), "save": (cold, (1, 0, 1, 0)),
                    "load": (warm, (0, 1, 0, 0))}
        for pos, mode in enumerate(order, 1):
            folder, expected = settings[mode]
            samples = []
            expect(probe(exe, folder, samples=samples), expected)
            writer.writerow([group, pos, mode, *samples])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixture", type=Path)
    parser.add_argument("--measure", action="store_true", help="time first guest execution in a fresh engine")
    parser.add_argument("--rounds", type=int, default=1, help="four-process publication rounds")
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error("--rounds must be positive")
    with tempfile.TemporaryDirectory(prefix="iNT X1 ") as folder:
        exe = args.fixture.resolve(strict=True)
        if args.measure:
            measure(exe, Path(folder))
        else:
            check(exe, Path(folder), args.rounds)
            print("X1 process reuse, mode isolation, damage recovery and concurrent publication passed")
