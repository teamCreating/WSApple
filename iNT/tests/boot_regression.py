"""Check a Phase 5A window capture against the 180-second RTX 3050 target."""
import argparse
import hashlib
import json
from pathlib import Path
import re


STAMP = r"pid=(\d+) version=(\d+) token=(\d+) surface=(\d+)"


def scanout(lines):
    start = adapter = frame = painted = None
    for line in lines:
        if match := re.search(r"boot-window-start tick=(\d+)", line):
            start = int(match[1])
        if match := re.search(r"system-gpu adapter=(.*RTX 3050.*?) luid=([0-9a-f]+) scanout=1\b", line):
            adapter = match.groups()
        # The auxiliary contrast snapshot may precede the brightness-gated
        # primary capture. Only the latter is correlated by phase5a.py.
        if match := re.search("system-panel " + STAMP + r" size=1170x2532 sequence=(\d+)", line):
            frame = match.groups()
        if match := re.search(r"system-gpu painted pid=(\d+) sequence=(\d+) surface=(\d+) "
                              r"luid=([0-9a-f]+) backend=(dcomp|d3d12) upload=0\b", line):
            painted = match.groups()
        if match := re.search("window-scanout " + STAMP + r" sequence=(\d+) tick=(\d+)", line):
            if start is None or not adapter or not frame or not painted:
                continue
            pid, _, _, surface, sequence = frame
            if match.groups()[:5] != frame or painted[:4] != (pid, sequence, surface, adapter[1]):
                continue
            elapsed = int(match[6]) - start
            return dict(adapter=adapter[0], luid=adapter[1], backend=painted[4], pid=int(pid),
                        version=int(frame[1]), token=int(frame[2]),
                        surface=int(surface), sequence=int(sequence), elapsedMs=elapsed,
                        withinBudget=0 <= elapsed < 180_000)
    raise ValueError("No timed panel capture matched an RTX 3050 zero-upload window paint")


def check(folder):
    report = json.loads((folder / "phase5a.json").read_text(encoding="utf-8"))
    with (folder / "startup.stderr.log").open(encoding="utf-8", errors="replace") as log:
        result = scanout(log)
    if not report["windowPaint"]["verified"] or not report["panelOutput"]["verified"]:
        raise ValueError("Phase 5A did not verify window and panel")
    for name in ("windowPaint", "panelOutput"):
        if any(report[name][key] != result[key] for key in ("pid", "version", "token", "surface", "sequence")):
            raise ValueError("Frame identity differs from the collector report")
    path = folder / "panel.bmp"
    with path.open("rb") as stream:
        result["sha256"] = hashlib.file_digest(stream, "sha256").hexdigest()
    if result["sha256"] != report["panelOutput"]["sha256"]:
        raise ValueError("Panel changed after collection")
    from PIL import Image, ImageChops
    with Image.open(path) as image:
        if image.format != "BMP" or image.size != (1170, 2532):
            raise ValueError("Unexpected panel format or dimensions")
        r, g, b = image.convert("RGB").split()
        levels = ImageChops.lighter(ImageChops.lighter(r, g), b).histogram()
        if min(sum(levels[:65]), sum(levels[160:])) < 512:
            raise ValueError("Displayed frame does not meet bootCaptureHasContrast thresholds")
    result.update(hostSha256=report["hostSha256"], bridgeSha256=report["bridgeSha256"],
                  preparedHomePrefs=report["preparedHomePrefs"], disabledJobs=len(report["disabledJobs"]),
                  runtimeExitCode=report["runtimeExitCode"], visualReviewRequired=True)
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    try:
        result = check(parser.parse_args().folder)
    except (OSError, KeyError, ValueError) as error:
        parser.error(str(error))
    print(json.dumps(result, indent=2))
    raise SystemExit(int(not result["withinBudget"]))
