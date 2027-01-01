"""Summarize all host counters, including workers killed before destructors."""
import argparse
import collections
import csv
import json
from pathlib import Path
import re
import struct
import sys

TOTAL = struct.Struct("<26Q")
SITE = struct.Struct("<QIIHHIQ")
FIELDS = ("pid guest start tick generated blocks translation_ns unwind rotations "
          "flushes published reused samples closed").split()
DETAILS = {0: [], 1: ["heat_samples", "spared"], 2: ["early", "proxy"],
           4: ("fresh_data partial_same skipped_splits host_write_tb invalidated_tb "
               "arena_flush region_count unmap_tb revoke_tb retained_jump_cache "
               "physical_unmaps empty_unmaps").split()}
FREQUENCY = 24_000_000


def pct(n, d):
    return round(n * 100 / d, 3) if d else None


def host_cost(series):
    idle = busy = guest = cycles = 0
    for a, b in zip(series, series[1:]):
        available = b["total"] - a["total"]
        if available <= 0:
            continue
        idle += b["idle"] - a["idle"]
        busy += available - (b["idle"] - a["idle"])
        for pid, values in b["workers"].items():
            old = a["workers"].get(pid)
            if old and old[0] == values[0]:
                guest += values[1] - old[1]
                cycles += values[2] - old[2]
    return dict(host_cpu_s=round(guest/1e7, 3), host_gcycles=round(cycles/1e9, 3),
                busy_pct=pct(busy, busy+idle), other_pct=pct(busy-guest, busy+idle),
                peak_hosts=max(len(x["workers"]) for x in series),
                peak_other_hosts=max(x["other"] for x in series),
                peak_private_mib=round(max(sum(v[3] for v in x["workers"].values()) for x in series)/1024),
                min_available_mib=min(x["available"] for x in series),
                min_headroom_mib=min(x["headroom"] for x in series),
                min_disk_mib=min(x["diskMiB"] for x in series))


def log_stats(folder, divisor, trace=False):
    text = (folder / "startup.stderr.log").read_text(encoding="utf-8", errors="replace")
    first = re.search(r"metric-first-clock tick=(\d+)", text)
    ticks = list(map(int, re.findall(r"metric-spawn pid=\d+ suspended=\d+ tick=(\d+)", text)))
    result = {"spawns": len(ticks)}
    if trace:
        # The metrics-only clock markers are absent in syscall traces.
        result["spawns"] = len(re.findall(
            r"^pc=[0-9a-f]+ posix_spawn\[244\] .*? pid=\d+ host-pid=\d+ suspended=\d+ -> 0$",
            text, re.M))
    for n in (64, 128, 192, 256, 320, 384):
        result[f"spawn{n}_s"] = (round((ticks[n-1] - int(first[1])) * divisor / FREQUENCY, 3)
                                  if first and len(ticks) >= n else None)
    result["panel"] = (folder / "panel.bmp").is_file() and "system-panel pid=" in text
    paths = {}
    for f in (folder / "workers").glob("*.stderr.log"):
        content = f.read_text(encoding="utf-8", errors="replace")
        for pid, path in re.findall(r"system-image pid=(\d+).*? path=([^\r\n]+)", content):
            paths.setdefault(int(pid), []).append(path)
    result["logged_images"] = sum(map(len, paths.values()))
    result["springboard"] = any(p.endswith("/SpringBoard") for group in paths.values() for p in group)
    return result, paths


def panel_stats(folder, info, meta, divisor):
    import hashlib
    from PIL import Image
    log = folder / "startup.stderr.log"
    text = log.read_text(encoding="utf-8", errors="replace")
    frame = folder / "panel.bmp"
    policy = (folder / "idroid-services.tsv").read_bytes()
    result = dict(clock_divisor=divisor, seed=meta["seed"], live_records=meta["live_records"],
                  policy=hashlib.sha256(policy).hexdigest(),
                  gpu_active="compositor=gpu metal=1" in text,
                  trace_verified=info.get("panelOutput", {}).get("verified", False))
    submission = re.search(r"system-panel pid=(\d+) version=(\d+).*?size=(\d+)x(\d+) sequence=(\d+)", text)
    if not frame.exists() or not submission:
        return result
    pid, version, width, height, seq = map(int, submission.groups())
    worker = (folder / "workers" / f"{pid}.stderr.log").read_text(encoding="utf-8", errors="replace")
    with Image.open(frame) as im:
        if im.size != (width, height):
            raise ValueError("Panel geometry differs from the reported dimensions")
        extrema = im.convert("RGB").getextrema()
    result.update(backboardd=bool(re.search(
        rf"system-image pid={pid} .*?version={version} .*?path=/usr/libexec/backboardd$", worker, re.M)),
        panel_sequence=seq, width=width, height=height,
        rgb_min=min(v[0] for v in extrema), rgb_max=max(v[1] for v in extrema),
        panel_file_s=round((frame.stat().st_birthtime_ns - log.stat().st_birthtime_ns) / 1e9, 3),
        panel_poll_s=round((meta["panel"]-meta["tick"])/1000, 3) if "panel" in meta else None)
    return result


def read_arm(path, images=()):
    meta = json.loads((path/"run.json").read_text())
    series = [json.loads(line) for line in (path/"host.jsonl").read_text().splitlines()]
    info = json.loads((path/"boot/phase5a.json").read_text(encoding="utf-8-sig"))
    item = {k:meta.get(k) for k in ("tag", "variant", "started", "profile", "limit", "slots",
                                     "sha", "bridge", "preload", "code", "images")}
    item.update(exit=info.get("exitClassification", {}).get("category"),
                guest_s=round(meta["timing"]["guestRunMs"]/1000, 3))
    item.update(host_cost(series))
    divisor = info["bootClockDivisor"]
    logged, programs = log_stats(path/"boot", divisor, meta.get("trace", False))
    item.update(logged)
    if meta.get("seed"):
        item.update(panel_stats(path/"boot", info, meta, divisor))
    if meta.get("trace"):
        item.update(directory=meta["directory"], producers=meta["producers"],
                    gpu_sha=meta["gpu_sha"], mode=info["bootMode"], evidence=info["evidenceMode"],
                    first_frame=info["firstFrame"], home_screen=info["homeScreen"],
                    operable=info["timing"]["operable"])
        if "panel" in meta:
            prefix = host_cost([row for row in series if row["tick"] <= meta["panel"]])
            for key in ("host_cpu_s", "host_gcycles", "other_pct"):
                item["to_panel_poll_" + key] = prefix[key]
    cpus = meta["efficiency"]
    totals = collections.Counter()
    sites, overflow, engines = [], 0, 0
    starts = collections.defaultdict(list)
    keys = FIELDS + DETAILS[meta["variant"]]
    if not keys[len(FIELDS):]:
        keys = FIELDS + ["heat_samples", "spared"]
    for f in sorted((path/"counters").glob("*.bin")):
        with f.open("rb") as stream:
            rec = dict(zip(keys, TOTAL.unpack(stream.read(TOTAL.size))))
            if images:
                starts[rec["guest"]].append(rec["start"])
            n = rec["samples"]
            overflow += max(n-4096, 0)
            for pc, flags, cflags, size, length, cpu, tick in SITE.iter_unpack(
                    stream.read(min(n, 4096) * SITE.size)):
                if tick:
                    sites.append((tick, engines, rec["guest"], (pc, flags, cflags, size),
                                  length, cpus[str(cpu)]))
            totals.update({k:rec[k] for k in keys[4:]})
            engines += 1
    if not engines or not sites:
        raise ValueError(f"Missing probes in {path}")
    if images:
        # An exec may create a second engine in one PID. Only pair unambiguous
        # sequences, as in matched.py. These are attach times, not readiness.
        by_image = collections.defaultdict(list)
        for pid, names in programs.items():
            stamps = starts[pid]
            if len(names) == len(stamps) == len(set(stamps)):
                for name, stamp in zip(names, sorted(stamps)):
                    by_image[Path(name).name].append(stamp)
        for name in images:
            stamps = by_image[name]
            item[f"{name}_attach_s"] = (min(stamps) - meta["tick"]) / 1000 if stamps else None
    seen = set()
    owners = {}
    same = cross = any_repeat = on_big = 0
    for tick, index, guest, key, length, rank in sorted(sites):
        own = (index, key) in seen
        shared = key in owners and owners[key] != guest
        same += own
        cross += shared
        any_repeat += own or shared
        on_big += rank == max(cpus.values())
        seen.add((index, key))
        if key in owners and owners[key] != guest:
            owners[key] = None
        else:
            owners[key] = guest
    item.update(engines=engines, **totals)
    item.update(generated_mib=round(totals["generated"]/2**20, 2),
                translation_s=round(totals["translation_ns"]/1e9, 3),
                ns_per_block=round(totals["translation_ns"]/totals["blocks"], 2),
                reused_pct=pct(totals["reused"], totals["blocks"]), sampled=len(sites),
                dropped=overflow, same_pct=pct(same, len(sites)), cross_pct=pct(cross, len(sites)),
                any_repeat_pct=pct(any_repeat, len(sites)), p_core_pct=pct(on_big, len(sites)))
    return item


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--image", action="append", default=[],
                        help="report earliest observed engine attach for a worker basename")
    parser.add_argument("arms", nargs="+", type=Path)
    args = parser.parse_args()
    rows = [read_arm(folder, args.image) for folder in args.arms]
    output = csv.DictWriter(sys.stdout, fieldnames=list(dict.fromkeys(k for row in rows for k in row)),
                            lineterminator="\n")
    output.writeheader()
    output.writerows(rows)
