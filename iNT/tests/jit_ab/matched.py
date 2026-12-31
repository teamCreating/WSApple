"""Compare completed instances of the same image or the same proxy -> target pair."""
from collections import defaultdict
from pathlib import Path
from statistics import median
import argparse
import csv
import re
import sys

from report import TOTAL, FIELDS, DETAILS, pct


def completed(folder):
    engines = defaultdict(list)
    details = DETAILS[int(folder.name[0])]
    for p in (folder / "counters").glob("*.bin"):
        with p.open("rb") as stream:
            values = TOTAL.unpack(stream.read(TOTAL.size))
        row = dict(zip(FIELDS + details, values))
        engines[row["guest"]].append(row)
    proxies, others = defaultdict(list), defaultdict(list)
    for log in sorted((folder / "boot/workers").glob("*.stderr.log"),
                      key=lambda f: int(f.name.split(".")[0])):
        pid = int(log.name.split(".")[0])
        programs = re.findall(r"system-image pid=\d+.*? path=([^\n]+)",
                              log.read_text(encoding="utf-8", errors="replace"))
        rows = sorted(engines[pid], key=lambda e: e["start"])
        if len(programs) != len(rows) or len({r["start"] for r in rows}) != len(rows):
            continue
        for i, (program, row) in enumerate(zip(programs, rows)):
            if not row["closed"] or not row["blocks"]:
                continue
            if program == "/usr/libexec/xpcproxy":
                if i+1 < len(rows):
                    proxies[programs[i+1]].append(row)
            else:
                others[program].append(row)
    return proxies, others


def describe(a, b):
    for kind, left, right in zip(("proxy_by_target", "other_by_path"), completed(a), completed(b)):
        pairs = [(x, y) for key in sorted(left.keys() & right.keys())
                 for x, y in zip(left[key], right[key])]
        if not pairs:
            continue
        for arm, records in zip((a.name, b.name), zip(*pairs)):
            total = lambda k: sum(r[k] for r in records)
            yield dict(group=kind, tag=arm, pairs=len(pairs), targets=len(left.keys() & right.keys()),
                       blocks=total("blocks"), generated=total("generated"), rotations=total("rotations"),
                       translation_ms=round(total("translation_ns") / 1e6, 3),
                       ns_per_block=round(total("translation_ns") / total("blocks"), 2),
                       median_ns_per_block=round(median(r["translation_ns"] / r["blocks"] for r in records), 2),
                       reused=total("reused"), reused_pct=pct(total("reused"),total("blocks")),
                       **{k: total(k) for k in DETAILS[int(a.name[0])]})


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("baseline", type=Path)
    parser.add_argument("trial", type=Path)
    args = parser.parse_args()
    rows = list(describe(args.baseline, args.trial))
    if not rows:
        raise ValueError("No completed images in common")
    writer = csv.DictWriter(sys.stdout, fieldnames=list(rows[0]), lineterminator="\n")
    writer.writeheader()
    writer.writerows(rows)
