# SPDX-License-Identifier: GPL-3.0-only
"""Collect dynamic dispatch coverage from a diagnostic single-guest host."""
import argparse
import json
import os
from pathlib import Path

from unicorn_guest_cycles import GUESTS, exclusive, sample


def counts(lines):
    expected = {"guest-budget": 7, "guest-slots": 8, "guest-dispatch": 15}
    data = {}
    for line in lines:
        name, *values = line.split()
        if name in data or len(values) != expected.get(name) or not all(v.isdigit() for v in values):
            raise ValueError(line)
        data[name] = list(map(int, values))
    if data.keys() != expected.keys():
        raise ValueError(f"Missing diagnostic counters: {expected.keys() - data.keys()}")
    charged, blocks = data["guest-budget"][:2]
    slots, dispatch = data["guest-slots"], data["guest-dispatch"]
    for i in range(4):
        if sum(slots[2*i:2*i+2]) != dispatch[3*i]:
            raise ValueError(f"Slot counts disagree with dispatch class {i}")
    lookups = sum(dispatch[:12])
    if not 0 < lookups <= blocks <= charged:
        raise ValueError((lookups, blocks, charged))
    alternate_hits = sum(slots[1::2])
    misses = sum(dispatch[1:12:3]) + sum(dispatch[2:12:3])
    return charged, lookups, alternate_hits, misses


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    for key in ("host", "guests", "sysroot", "output"):
        cli.add_argument(key, type=Path)
    cli.add_argument("--cpus", nargs="+", type=int, required=True)
    cli.add_argument("--cases", choices=GUESTS, nargs="+", default=list(GUESTS))
    cli.add_argument("--timeout", type=int, default=60)
    args = cli.parse_args()
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("IUWP_PROFILE_")}
    env["IUWP_PROFILE_DISPATCH"] = "1"
    with exclusive(), args.output.open("x", encoding="utf8") as dest:
        for cpu in args.cpus:
            for case in args.cases:
                lines = sample(args.host.resolve(), args, case, cpu, env, diagnostic=True)
                charged, lookups, alternate, misses = counts(lines)
                print(json.dumps(dict(cpu=cpu, guest=case, counters=lines)), file=dest, flush=True)
                print(cpu, case, f"lookups/charged={lookups/charged:.3%}",
                      f"alternate/lookup={alternate/lookups:.3%}",
                      f"full-table-or-exit/lookup={misses/lookups:.3%}")


if __name__ == "__main__":
    main()
