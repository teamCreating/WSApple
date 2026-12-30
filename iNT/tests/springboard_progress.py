#!/usr/bin/env python3
"""Compare SpringBoard progress in two Phase5A evidence directories.

Reads evidence incrementally and prints a JSON report to stdout. No evidence is
modified. Run: python -B iNT/tests/springboard_progress.py BASELINE_DIR CANDIDATE_DIR
"""
from __future__ import annotations

import argparse
import json
import re
from pathlib import Path
from typing import Any, Iterator

from phase5a import IMAGE, LAUNCHD_NO_AKS, SB_AKS_LOOKUP, SPAWN, TARGETS


SPRINGBOARD_PATH = TARGETS["com.apple.SpringBoard"]
WORKER_NAME = re.compile(r"^(\d+)\.stderr\.log$")
BOOT_LOOKUP = re.compile(r"boot-lookup=([^\s]+)")
IPC = re.compile(r"\bipc=([a-zA-Z0-9_-]+)")


def iter_lines(path: Path) -> Iterator[tuple[int, str]]:
    try:
        with path.open("r", encoding="utf-8", errors="replace") as stream:
            for number, line in enumerate(stream, 1):
                yield number, line.rstrip("\r\n")
    except OSError:
        return


def worker_candidates(directory: Path) -> list[dict[str, Any]]:
    workers = directory / "workers"
    if not workers.is_dir():
        return []
    found: list[dict[str, Any]] = []
    for path in sorted(workers.glob("*.stderr.log"), key=lambda item: item.name):
        name_match = WORKER_NAME.fullmatch(path.name)
        if not name_match:
            continue
        filename_pid = int(name_match.group(1))
        for line_number, line in iter_lines(path):
            image = IMAGE.fullmatch(line)
            if image and image.group(7) == SPRINGBOARD_PATH and int(image.group(1)) == filename_pid:
                found.append({"pid": filename_pid, "path": str(path.resolve()),
                              "image_line": line_number, "image_raw": line})
                break
            if line_number >= 80:
                break
    return found


def launch_order(directory: Path) -> list[dict[str, Any]]:
    events: list[dict[str, Any]] = []
    for line_number, line in iter_lines(directory / "startup.stderr.log"):
        spawn = SPAWN.fullmatch(line)
        if spawn and spawn.group(1) == SPRINGBOARD_PATH:
            events.append({"pid": int(spawn.group(2)), "line": line_number, "raw": line})
    return events


def select_worker(directory: Path) -> dict[str, Any]:
    candidates = worker_candidates(directory)
    starts = launch_order(directory)
    result: dict[str, Any] = {"status": "unavailable", "selected": None,
                              "selection_reason": None, "candidates": candidates,
                              "springboard_spawn_events": starts}
    if not candidates:
        result["reason"] = "No worker log has a matching filename PID and exact SpringBoard system-image path."
        return result
    by_pid = {candidate["pid"]: candidate for candidate in candidates}
    if len(candidates) == 1:
        result.update(status="available", selected=candidates[0],
                      selection_reason="Only exact filename-PID/image-path match.")
        return result
    candidate_pids = set(by_pid)
    matching_starts = [event for event in starts if event["pid"] in candidate_pids]
    if matching_starts:
        selected_start = matching_starts[-1]
        selected = by_pid[selected_start["pid"]]
        result.update(status="available", selected=selected,
                      selection_reason="Selected the latest exactly matched SpringBoard spawn in startup.stderr.log.",
                      selected_spawn_line=selected_start["line"])
        return result
    result["status"] = "unavailable"
    result["reason"] = "Multiple exact SpringBoard workers exist and startup log has no matching spawn to select one."
    return result


def event_result(line: str) -> str:
    if re.search(r"->\s*errno\s+[0-9a-f]+", line, re.IGNORECASE):
        return "failed"
    if "-> waiting" in line:
        return "waiting"
    if re.search(r"->\s*0\s*$", line):
        return "success"
    return "unknown"


def semantic_event(line_number: int, line: str) -> dict[str, Any] | None:
    aks = SB_AKS_LOOKUP.fullmatch(line)
    if aks:
        kr = int(aks.group(1))
        return {"kind": "aks_lookup", "kr": kr,
                "result": "success" if kr == 0 else "not_found",
                "line": line_number,
                "signature": f"aks_lookup:kr={kr}", "raw": line}
    lookup = BOOT_LOOKUP.search(line)
    if lookup:
        ipc = IPC.search(line)
        result = event_result(line)
        return {"kind": "boot_lookup", "target": lookup.group(1),
                "ipc": ipc.group(1) if ipc else None, "result": result,
                "line": line_number,
                "signature": f"boot_lookup:{lookup.group(1)}:{ipc.group(1) if ipc else '-'}:{result}",
                "raw": line}
    return None


def startup_aks_markers(directory: Path) -> dict[str, Any]:
    missing: list[dict[str, Any]] = []
    for line_number, line in iter_lines(directory / "startup.stderr.log"):
        if LAUNCHD_NO_AKS.search(line):
            missing.append({"line": line_number, "raw": line})
    return {"missing_service_notice_count": len(missing), "missing_service_notices": missing[:8]}


def startup_anchors(directory: Path) -> dict[str, Any]:
    needles = ("boot-window-start", "boot-contrast", "system-panel", "system-paint",
               "window-scanout", "system-gpu", "screenstate")
    first: list[dict[str, Any]] = []
    last: list[dict[str, Any]] = []
    count = 0
    for line_number, line in iter_lines(directory / "startup.stderr.log"):
        low = line.lower()
        if any(needle in low for needle in needles):
            event = {"line": line_number, "raw": line}
            count += 1
            if len(first) < 12:
                first.append(event)
            last.append(event)
            if len(last) > 12:
                last.pop(0)
    return {"count": count, "first": first, "last": last}


def phase_summary(directory: Path) -> dict[str, Any]:
    try:
        data = json.loads((directory / "phase5a.json").read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return {"available": False}
    keys = ("runtimeExitCode", "timedOut", "firstFrame", "homeScreen", "windowPaint",
            "panelOutput", "bootShutdown", "launchdVerified")
    result = {"available": True, **{key: data[key] for key in keys if key in data}}
    readiness = data.get("firstBootReadiness")
    if isinstance(readiness, dict):
        result["firstBootReadiness"] = readiness
        result["screenState"] = readiness.get("screenState")
        result["appleKeyStoreReady"] = readiness.get("appleKeyStoreReady")
        result["springBoardUiEvidence"] = readiness.get("springBoardUiEvidence", {})
    return result


def collect_run(directory: Path) -> dict[str, Any]:
    selection = select_worker(directory)
    selected = selection["selected"]
    events: list[dict[str, Any]] = []
    aks_events: list[dict[str, Any]] = []
    near_matches: list[dict[str, Any]] = []
    first_context: list[dict[str, Any]] = []
    prior: list[tuple[int, str]] = []
    context_end: int | None = None
    if selected:
        for line_number, line in iter_lines(Path(selected["path"])):
            event = semantic_event(line_number, line)
            if event:
                events.append(event)
                if event["kind"] == "aks_lookup":
                    aks_events.append(event)
                    if not first_context:
                        first_context.extend({"line": number, "raw": text} for number, text in prior[-5:])
                        first_context.append({"line": line_number, "raw": line})
                        context_end = line_number + 5
            elif "mig=2809" in line and "arg1=37" in line and len(near_matches) < 12:
                near_matches.append({"line": line_number, "raw": line})
            if context_end is not None and line_number > first_context[-1]["line"] and line_number <= context_end:
                first_context.append({"line": line_number, "raw": line})
            prior.append((line_number, line))
            if len(prior) > 5:
                prior.pop(0)

    if selection["status"] != "available":
        aks_status = "unavailable"
    elif not aks_events:
        aks_status = "unavailable" if near_matches else "not_observed"
    else:
        successes = sum(event["kr"] == 0 for event in aks_events)
        failures = len(aks_events) - successes
        if successes and failures:
            aks_status = "partial_failure"
        elif successes:
            aks_status = "succeeded"
        else:
            aks_status = "failed"

    return {"label": directory.name, "directory": str(directory.resolve()),
            "worker_selection": selection,
            "springboard_pid": selected["pid"] if selected else None,
            "worker_log": selected["path"] if selected else None,
            "aks": {"status": aks_status, "lookup_count": len(aks_events),
                    "ok": sum(event["kr"] == 0 for event in aks_events),
                    "not_found": sum(event["kr"] != 0 for event in aks_events),
                    "events_first": aks_events[:8], "events_last": aks_events[-8:],
                    "first_query_context": first_context, "near_matches": near_matches,
                    "launchd_markers": startup_aks_markers(directory)},
            "semantic_events": events,
            "startup_anchors": startup_anchors(directory),
            "phase_summary": phase_summary(directory)}


def compare_runs(baseline: dict[str, Any], candidate: dict[str, Any]) -> dict[str, Any]:
    left = baseline["semantic_events"]
    right = candidate["semantic_events"]
    prefix = 0
    while prefix < min(len(left), len(right)) and left[prefix]["signature"] == right[prefix]["signature"]:
        prefix += 1
    if any(run["worker_selection"]["status"] != "available" for run in (baseline, candidate)):
        divergence = {"status": "unavailable"}
    elif prefix < len(left) and prefix < len(right):
        divergence = {"status": "found", "index": prefix,
                      "baseline": {key: left[prefix][key] for key in ("signature", "line", "raw")},
                      "candidate": {key: right[prefix][key] for key in ("signature", "line", "raw")}}
    elif len(left) != len(right):
        remaining = left[prefix] if prefix < len(left) else right[prefix]
        ended = baseline["label"] if prefix >= len(left) else candidate["label"]
        divergence = {"status": "one_sequence_ends_first", "index": prefix,
                      "ended": ended, "next_event": remaining}
    else:
        divergence = {"status": "no_divergence", "index": prefix}
    left_first: dict[str, int] = {}
    right_first: dict[str, int] = {}
    for event in left:
        left_first.setdefault(event["signature"], event["line"])
    for event in right:
        right_first.setdefault(event["signature"], event["line"])
    shared = [{"signature": key, "baseline_line": left_first[key], "candidate_line": right_first[key]}
              for key in left_first if key in right_first]
    return {"first_meaningful_divergence": divergence, "shared_stable_anchors": shared[:30],
            "semantic_event_counts": {baseline["label"]: len(left), candidate["label"]: len(right)}}


def analyze(baseline_dir: Path, candidate_dir: Path) -> dict[str, Any]:
    baseline = collect_run(baseline_dir)
    candidate = collect_run(candidate_dir)
    return {"schema": "springboard-progress/v2", "runs": [baseline, candidate],
            "comparison": compare_runs(baseline, candidate)}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    args = parser.parse_args()
    print(json.dumps(analyze(args.baseline, args.candidate), indent=2, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
