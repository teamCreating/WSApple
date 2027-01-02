# SPDX-License-Identifier: GPL-3.0-only
"""Partition each P0 interval once and attribute PC samples to guest image families."""
import argparse
from collections import Counter
import csv
from dataclasses import dataclass
import json
from pathlib import Path
import re

from profile_runs import HERE, orders


@dataclass
class GuestMarker:
    phase: str
    ns: int


@dataclass
class Marker(GuestMarker):
    engine: int
    translate: int
    blocks: int
    events: int
    samples: Counter


def parse(text, markers_only=False):
    markers, guest, samples = [], [], Counter()
    diagnostics = []
    for line in text.splitlines():
        if not line.strip():
            continue
        if line.startswith("iNTPhaseSample "):
            _, image, count = line.split()
            if not count.isdecimal() or not int(count):
                raise ValueError("Invalid sample count")
            samples[image] += int(count)
        elif line.startswith("iNTPhase "):
            _, phase, *fields = line.split()
            values = list(map(int, fields))
            if len(values) != 5 or min(values) < 0:
                raise ValueError(f"Invalid timing record {line}")
            markers.append(Marker(phase, *values, samples.copy()))
        elif line.startswith("iUWPFrame "):
            _, stamp, tag = line.split()
            if not stamp.isdecimal() or (guest and int(stamp) * 1000 < guest[-1].ns):
                raise ValueError("Invalid guest timestamp")
            guest.append(GuestMarker(tag, int(stamp) * 1000))
        else:
            diagnostics.append(line)
    if markers_only and (markers or samples):
        raise ValueError("Unexpected host profiling in guest-only run")
    if not markers_only and [m.phase for m in markers] != [m.phase for m in guest]:
        raise ValueError("Unpaired host/guest phase markers")
    warnings = "\n".join(diagnostics)
    warnings, state = re.subn(r"[^\n]*Error writing archived restorable state: [^\n]*\n"
                              r" +Folder\n\), NSFilePath=/Data/Library/Saved Application State/"
                              r"[^\n]*Permission denied[^\n]*", "", warnings)
    warnings, font = re.subn(r"[^\n]*Requested font not available [^\n]*fallback to LastResort\.",
                             "", warnings)
    if warnings.strip():
        raise ValueError(f"Unexpected stderr ({len(warnings)} characters)")
    a = Marker("start", 0, 0, 0, 0, 0, Counter())
    for b in markers:
        if any(getattr(b, f) < getattr(a, f) for f in ("ns", "engine", "translate", "blocks", "events")):
            raise ValueError("Non-monotonic phase counters")
        if not b.translate - a.translate <= b.engine - a.engine <= b.ns - a.ns:
            raise ValueError("Translation, engine and wall clocks are inconsistent")
        a = b
    return (guest if markers_only else markers), state, font


def metrics(begin, end, frames):
    elapsed = end.ns - begin.ns
    engine = end.engine - begin.engine
    jit = end.translate - begin.translate
    points = end.samples - begin.samples
    render, paint, ui_engine, ui_jit = 0, 0, 0, 0
    ui_samples, before_samples = Counter(), Counter()
    before = 0
    for frame in frames:
        a, b = frame["compose"], frame["submit"]
        # A scripted tap produces down and up before composition. Measure
        # from down, excluding the gaps between successive submitted frames
        # and the next input. Launch has no associated input.
        if "down" in frame:
            before += a.ns - frame["down"].ns
            before_samples += a.samples - frame["down"].samples
        render += b.ns - a.ns
        ui_engine += b.engine - a.engine
        ui_jit += b.translate - a.translate
        paint += frame["painted"].ns - frame["paint"].ns
        ui_samples += b.samples - a.samples
    # The raw render and paint windows overlap the engine clocks. Attribute
    # compilation first, then composition, then split the remaining work.
    partition = dict(translate=jit, compose_ex_jit=render - ui_jit,
                     engine_elsewhere=engine - jit - (ui_engine - ui_jit),
                     other_elsewhere=elapsed - engine - (render - ui_engine))
    if min(partition.values()) < 0 or sum(partition.values()) != elapsed:
        raise ValueError(f"Invalid phase partition {partition}")
    times = dict(wall=elapsed, **partition, input_to_compose=before, compose=render, paint=paint,
                 compose_jit=ui_jit, engine_ex_jit=engine - jit)
    if not 0 <= paint <= render <= elapsed - before:
        raise ValueError("Invalid input or paint window")
    names = ("SwiftUI", "SwiftUICore", "AttributeGraph", "UIKitCore", "libswiftCore.dylib",
             "QuartzCore", "CoreGraphics")
    graph = names[:3]
    return {**{key + "_ms": f"{value / 1e6:.4f}" for key, value in times.items()},
            "translations": end.blocks - begin.blocks, "engine_events": end.events - begin.events,
            "samples": points.total(), **{key: points[key] for key in names},
            "objc": sum(n for name, n in points.items() if name.startswith("libobjc")),
            "input_samples": before_samples.total(),
            "graph_before_compose": sum(before_samples[n] for n in graph),
            "ui_samples": ui_samples.total(), "graph_in_compose": sum(ui_samples[n] for n in graph)}


def intervals(case, markers, markers_only=False, guest_detail=False):
    frame_keys = ["compose", "layout", "sample", "paint", "painted", "submit"]
    actions, reset = len(case["action"]), len(case["reset"])
    if not actions or not reset:
        raise ValueError("Specify an action and a reset")
    expected = ["loaded", *frame_keys] + ["submitted", "input", "input", *frame_keys] * (2 * actions + reset)
    if [m.phase for m in markers] != expected:
        raise ValueError("Expected one initial frame and one frame per down/up pair")
    frames = []
    for i, marker in enumerate(markers):
        if marker.phase == "compose":
            frames.append({m.phase: m for m in markers[i:i+len(frame_keys)]})
    inputs = [m for m in markers if m.phase == "input"][::2]
    for frame, down in zip(frames[1:], inputs, strict=True):
        frame["down"] = down
    # The reset is deliberately excluded from both action windows.
    first = (inputs[0], frames[actions]["submit"], frames[1:actions+1])
    repeat = (inputs[actions + reset], frames[-1]["submit"], frames[-actions:])
    if markers_only:
        # The guest clock starts at "loaded", later than host startup.
        for tag, (start, end, window) in (("first", first), ("repeat", repeat)):
            yield tag, f"{(end.ns - start.ns) / 1e6:.3f}"
            if guest_detail:
                before = sum(f["compose"].ns - f["down"].ns for f in window)
                render = sum(f["submit"].ns - f["compose"].ns for f in window)
                yield tag + "_input_to_compose", f"{before / 1e6:.3f}"
                yield tag + "_compose", f"{render / 1e6:.3f}"
        return
    zero = Marker("start", 0, 0, 0, 0, 0, Counter())
    yield "launch", metrics(zero, frames[0]["submit"], frames[:1])
    yield "first", metrics(*first)
    yield "through_first", metrics(zero, frames[actions]["submit"], frames[:actions+1])
    yield "repeat", metrics(*repeat)


def summarize(root, cases, markers_only=False, baseline=False, memory_pair=False):
    schedule = orders(markers_only, baseline, memory_pair)
    expected = {(c["name"], group, pos, key): (i, c) for group, order in enumerate(schedule, 1)
                for i, c in enumerate(cases) for pos, key in enumerate(order, 1)}
    with (root / "runs.csv").open(encoding="utf-8") as stream:
        runs = list(csv.DictReader(stream))
    for run in runs:
        name, group, pos, key = run["case"], int(run["round"]), int(run["position"]), run["host"]
        if (name, group, pos, key) not in expected:
            raise ValueError(f"Duplicate or unexpected run {name} {group} {pos} {key}")
        index, case = expected.pop((name, group, pos, key))
        path = root / f"{index}-{group}-{key}.log"
        if run["rgb_sha256"] != case["rgb"]:
            raise ValueError(f"Unexpected pixels for {path}")
        try:
            marks, state, font = parse(path.read_text(encoding="utf-8"), markers_only)
            if int(run["submits"]) != sum(m.phase == "submit" for m in marks):
                raise ValueError("Inconsistent frame count")
            if markers_only:
                detail = baseline or memory_pair
                timing = dict(run, state_warnings=state, font_warnings=font)
                if detail:
                    submissions = [m for m in marks if m.phase == "submit"]
                    if len(submissions) <= len(case["action"]):
                        raise ValueError("Missing first action submission")
                    first_end = submissions[len(case["action"])]
                    timing["loaded_through_first_ms"] = f"{(first_end.ns - marks[0].ns) / 1e6:.3f}"
                for tag, value in intervals(case, marks, markers_only=True, guest_detail=detail):
                    timing[tag + "_ms"] = value
                yield timing
                continue
            for tag, data in intervals(case, marks):
                yield dict(case=name, round=group, position=pos, host=key, phase=tag,
                           state_warnings=state, font_warnings=font, **data)
        except ValueError as exc:
            raise ValueError(f"{path.name} {exc}") from exc
    if expected:
        raise ValueError(f"Missing {len(expected)} runs")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--cases", type=Path, default=HERE / "phase_cases.json")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--with-baseline", action="store_true", help="validate the four-host schedule")
    parser.add_argument("--memory-pair", action="store_true", help="validate the two-host memory control")
    parser.add_argument("--markers-only", action="store_true",
                        help="extract first and repeat timings from the guest clock control")
    args = parser.parse_args()
    cases = json.loads(args.cases.read_text(encoding="utf-8"))
    rows = list(summarize(args.directory, cases, args.markers_only, args.with_baseline, args.memory_pair))
    with args.output.open("w", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(rows[0]), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


if __name__ == "__main__":
    main()
