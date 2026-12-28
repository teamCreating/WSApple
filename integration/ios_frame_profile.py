"""Correlate Metal submissions with guest execution samples and Windows paints."""
import argparse
from collections import Counter, defaultdict
import csv
import json
import math
from pathlib import Path
import re
import statistics


def command_names():
    # Use the bridge's contiguous wire enum. Slot zero is the host snapshot.
    header = Path(__file__).resolve().parents[1] / "iNT/src/guest/present.h"
    enum = re.search(r"enum\s*\{\s*IuwpLibrary\s*=\s*1\s*,([^}]+)}", header.read_text(encoding="utf-8"))
    if not enum:
        raise ValueError("Missing GPU command enum")
    return ["Scanout", "Library", *re.findall(r"\bIuwp(\w+)", enum[1]), "ClearTexture"]


def parse(lines):
    frames, paints = {}, {}
    commands, samples = defaultdict(dict), defaultdict(Counter)
    traps = defaultdict(list)
    details, gpu, workers = {}, Counter(), {}
    names = command_names()
    active = None
    queued, spans = {}, defaultdict(Counter)
    for line in lines:
        if not line.startswith("iNT"):
            continue
        parts = line.split()
        if len(parts) < 2:
            continue
        tag, number, *values = parts
        try:
            if tag == "iNTFrame" and len(values) == 10:
                index = int(number)
                if index in frames:
                    raise RuntimeError("Duplicate submission. Use one host run per trace.")
                frames[index] = tuple(map(int, values))
                gpu.clear()
            elif tag == "iNTGpuTime" and number in ("render", "copy", "combined", "direct") and len(values) == 1:
                # Only one worker can access the bridge at a time. Its
                # timestamps may arrive on either side of the frame marker.
                target = spans[active] if active is not None else gpu
                target[number] += int(values[0])
            elif tag == "iNTGpuBegin":
                active = int(number)
            elif tag == "iNTGpuEnd":
                active = None
            elif tag == "iNTQueued" and len(values) == 1:
                queued[int(number)] = int(values[0])
            elif tag == "iNTWorker" and len(values) == 3:
                workers[int(number)] = tuple(map(int, values))
            elif tag == "iNTWake" and len(values) == 4:
                count, planned, late, early = map(int, values)
                details[int(number)] = dict(wakes=count, requested_ms=planned/1e6,
                                             late_ms=late/1e6, early_ms=early/1e6,
                                             gpu_ms=sum(gpu.values())/1e6 if gpu else None,
                                             **{"gpu_"+k+"_ms": v/1e6 for k, v in gpu.items()})
                gpu.clear()
            elif tag == "iNTMetal" and len(values) == 5:
                op, calls, ns, peak, size = map(int, values)
                name = names[op] if 0 <= op < len(names) else str(op)
                commands[int(number)][name] = (calls, ns, peak, size)
            elif tag == "iNTFramePC" and len(values) >= 2:
                page = int(values[0], 16)
                samples[int(number)][(" ".join(values[1:]), page)] += 1
            elif tag == "iNTLongTrap" and len(values) == 3:
                traps[int(number)].append((values[1] + "[" + str(int(values[0])) + "]", int(values[2])))
            elif tag == "iNTPaint" and len(values) == 3:
                paints.setdefault(int(number), (int(values[0]), int(values[1]), values[2]))
        except ValueError:
            continue  # Truncated or interleaved diagnostics.
    for i, token in queued.items():
        info = details.setdefault(i, {})
        for kind, duration in spans.get(token, {}).items():
            key = "gpu_" + kind + "_ms"
            info[key] = info.get(key, 0) + duration/1e6
            info["gpu_ms"] = (info.get("gpu_ms") or 0) + duration/1e6
    for i, (cycles, writing, cpu) in workers.items():
        info = details.setdefault(i, {})
        info.update(worker_log_ms=writing/1e6, processor=cpu)
        previous = workers.get(i - 1)
        if previous and cycles >= previous[0]:
            info["worker_cycles"] = cycles - previous[0]
    return frames, paints, commands, samples, traps, details


def percentiles(values):
    data = sorted(values)
    if not data:
        return {}
    def quantile(p):
        index = (len(data) - 1) * p
        base = int(index)
        return round(data[base] + (index - base) * (data[math.ceil(index)] - data[base]), 3)
    return dict(p50=quantile(.50), p95=quantile(.95), p99=quantile(.99), maximum=quantile(1))


def hotspots(pages):
    images = Counter()
    for (image, _), count in pages.items():
        images[image] += count
    return dict(samples=sum(images.values()), images=images.most_common(10),
                pages=[dict(image=name, page=hex(page), samples=count)
                       for (name, page), count in pages.most_common(10)])


def analyze(lines, first=2, last=None, threshold=None):
    frames, paints, commands, samples, slow_calls, details = parse(lines)
    rows = []
    totals = defaultdict(Counter)
    all_samples = Counter()
    long_traps = Counter()
    for i in sorted(frames):
        if i < first or (last is not None and i > last) or i - 1 not in frames:
            continue
        delta = [b - a for a, b in zip(frames[i-1][:8], frames[i][:8])]
        if min(delta) < 0 or not delta[0]:
            raise ValueError(f"nonmonotonic frame counters at {i}")
        interval, emu, translation, traps, scheduler, waits, blocks, fills = delta
        metal = sum(c[1] for c in commands[i].values())
        for name, (calls, ns, peak, size) in commands[i].items():
            total = totals[name]
            total.update(calls=calls, ns=ns, bytes=size)
            total["peak"] = max(total["peak"], peak)
        all_samples.update(samples[i])
        for name, elapsed in slow_calls[i]:
            long_traps[name] += elapsed
        longest = max(slow_calls[i], key=lambda item: item[1], default=(None, 0))
        paint = paints.get(i)
        cost = max(commands[i], key=lambda k: commands[i][k][1], default=None)
        top = samples[i].most_common(1)
        rows.append(dict(frame=i, interval_ms=interval/1e6, execution_ms=(emu-translation-traps)/1e6,
                         translation_ms=translation/1e6, metal_ms=metal/1e6,
                         other_trap_ms=(traps-metal)/1e6, scheduler_ms=(scheduler-waits)/1e6,
                         wait_ms=waits/1e6, outside_ms=(interval-emu-scheduler)/1e6,
                         blocks=blocks, tlb_fills=fills, largest_op=cost,
                         longest_trap=longest[0], longest_trap_ms=longest[1]/1e6 if longest[0] else None,
                         largest_op_ms=commands[i][cost][1]/1e6 if cost else 0,
                         samples=sum(samples[i].values()), top_image=top[0][0][0] if top else None,
                         top_page=hex(top[0][0][1]) if top else None,
                         backend=paint[2] if paint else None, paint_ms=paint[1]/1e6 if paint else None,
                         submit_to_paint_ms=(paint[0]-frames[i][0])/1e6 if paint else None))
        extra = details.get(i, {})
        for k in ("worker_cycles", "worker_log_ms", "processor", "wakes", "requested_ms", "late_ms", "early_ms", "gpu_ms",
                  "gpu_render_ms", "gpu_copy_ms", "gpu_combined_ms", "gpu_direct_ms"):
            rows[-1][k] = extra.get(k)
    if not rows:
        raise ValueError("No consecutive Metal submissions in the requested range")
    if threshold is None:
        threshold = statistics.median(r["interval_ms"] for r in rows) * 1.5
    if not math.isfinite(threshold) or threshold <= 0:
        raise ValueError("Expected a positive finite threshold in ms")
    slow_samples = Counter()
    for row in rows:
        row["slow"] = row["interval_ms"] > threshold
        if row["slow"]:
            slow_samples.update(samples[row["frame"]])
    slow = [r for r in rows if r["slow"]]
    def metrics(group):
        return {key: percentiles(r[key] for r in group if r[key] is not None)
                for key in rows[0] if key.endswith("_ms") or key in ("blocks", "tlb_fills")}
    report = dict(first=rows[0]["frame"], last=rows[-1]["frame"], intervals=len(rows),
                  skipped_intervals=rows[-1]["frame"]-rows[0]["frame"]+1-len(rows),
                  fps=1000*len(rows)/sum(r["interval_ms"] for r in rows),
                  paints=Counter(r["backend"] or "unobserved" for r in rows),
                  threshold_ms=threshold, slow_count=len(slow), metrics=metrics(rows),
                  slow_metrics=metrics(slow), cpu=hotspots(all_samples), slow_cpu=hotspots(slow_samples),
                  long_traps_ms={name: value/1e6 for name, value in long_traps.most_common()},
                  commands={name: dict(calls=c["calls"], total_ms=c["ns"]/1e6,
                                       longest_ms=c["peak"]/1e6, bytes=c["bytes"])
                            for name, c in totals.items()},
                  worst=sorted(slow, key=lambda r: -r["interval_ms"])[:10])
    return report, rows


def render_html(report, rows):
    template = Path(__file__).with_suffix(".html").read_text(encoding="utf-8")
    payload = dict(rows=rows, threshold=report["threshold_ms"], fps=report["fps"])
    # Image names may originate in the guest. Keep them within the JSON literal.
    data = json.dumps(payload, separators=(",", ":"), allow_nan=False).replace("<", "\\u003c")
    return template.replace("PROFILE_DATA", data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    parser.add_argument("--first", type=int, default=2)
    parser.add_argument("--last", type=int)
    parser.add_argument("--threshold-ms", type=float)
    parser.add_argument("--csv", type=Path)
    parser.add_argument("--html", type=Path)
    args = parser.parse_args()
    with args.trace.open(encoding="utf-8", errors="replace") as source:
        report, rows = analyze(source, args.first, args.last, args.threshold_ms)
    if args.csv:
        with args.csv.open("x", encoding="utf-8", newline="") as out:
            writer = csv.DictWriter(out, fieldnames=rows[0], lineterminator="\n")
            writer.writeheader()
            writer.writerows(rows)
    if args.html:
        with args.html.open("x", encoding="utf-8") as out:
            out.write(render_html(report, rows))
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
