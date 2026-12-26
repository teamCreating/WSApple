"""Check an installed, audio-producing Metal IPA on a Windows playback endpoint."""
import argparse
import json
import os
from pathlib import Path
import plistlib
import re
import subprocess
import sys

from PIL import Image
from PIL.PngImagePlugin import PngInfo

from ios_evidence import experiment_metadata


def capture_steps(frames, taps):
    """Translate input-ready drawable indices to the launcher's relative waits."""
    steps = []
    last = 0
    for number, point in taps:
        index = int(number)
        x, y = map(float, point.split(","))
        if not (last < index <= frames and 0 <= x <= 1 and 0 <= y <= 1):
            raise ValueError("expected increasing tap frames in range and normalized coordinates")
        if index > last + 1:
            steps.extend(["--wait-frames", str(index - last - 1)])
        steps.extend(["--tap", point])
        last = index
    if last < frames:
        steps.extend(["--wait-frames", str(frames - last)])
    return steps


def delivered_in_order(report, requested, frames):
    taps = report["taps"]
    if len(taps) != len(requested) or not report["captured_drawable"]:
        return False
    previous = actual = 0
    for (number, _), row in zip(requested, taps):
        if "poll_us" not in row or row["drawable"] - actual < int(number) - previous:
            return False
        previous, actual = int(number), row["drawable"]
    return report["captured_drawable"] - actual >= frames + 1 - previous


def tap_timings(trace):
    """Measure capture-path boundaries only. Neither output identifies a game hit."""
    rows = {}
    pending = []
    pattern = (rb"capture (?:Metal drawable=(\d+) size=\d+x\d+ capture_us=(\d+)"
               rb"|tap=(\d+) (?:drawable=(\d+) enqueue_us=(\d+)|poll_us=(\d+)"
               rb"|audio_write_us=(\d+) rate=(\d+)))")
    for match in re.finditer(pattern, trace):
        frame, capture, seq, start, enqueue, poll, audio, rate = (
            int(value) if value else None for value in match.groups())
        if frame is not None:
            for row in pending:
                if frame > row["drawable"] and capture >= row["poll_us"]:
                    row["next_capture_ms"] = (capture - row["enqueue_us"]) / 1000
            pending.clear()
        elif enqueue is not None:
            rows[seq] = dict(tap=seq, drawable=start, enqueue_us=enqueue)
        elif seq in rows:
            row = rows[seq]
            if poll is not None and poll >= row["enqueue_us"]:
                row.update(poll_us=poll, poll_ms=(poll - row["enqueue_us"]) / 1000)
                pending.append(row)
            if audio is not None and "poll_us" in row and audio >= row["poll_us"]:
                row.update(next_audio_write_ms=(audio - row["enqueue_us"]) / 1000, rate=rate)
    return list(rows.values())


def inspect_run(trace, frame, rc, expected_drawable):
    captures = re.findall(rb"capture Metal drawable=(\d+) size=(\d+)x(\d+)", trace)
    drawable = int(captures[-1][0]) if captures else None
    presented = re.findall(rb"iUWPGPU present (\d+)x(\d+)(?: resident=[01])? status=0\b", trace)
    audio = re.findall(rb"iUWPAudio stopped callbacks=(\d+) submitted=(\d+) nonzero=(\d+) error=(-?\d+)", trace)
    streams = [dict(zip(("callbacks", "submitted", "nonzero", "error"), map(int, row))) for row in audio]
    played = re.findall(rb"audio WASAPI submitted=(\d+) position=(\d+) clock_status=0\b", trace)
    failures = []
    if rc:
        failures.append("launch or shutdown failed")
    if not presented:
        failures.append("no successful Metal presentation")
    taps = tap_timings(trace)
    # The host suspends the script while queued input awaits delivery.
    # Every tap and the final capture must still respect the intervening waits.
    if drawable is None or drawable < expected_drawable or (not taps and drawable != expected_drawable):
        failures.append("requested Metal drawable was not captured")
    if frame is None:
        failures.append("no capture")
    else:
        if captures and frame.size != tuple(map(int, captures[-1][1:])):
            failures.append("capture dimensions do not match the final Metal drawable")
        if frame.getcolors(1) is not None:
            failures.append("solid color capture")
    if b"Compiler encountered XPC_ERROR_CONNECTION_INVALID" in trace:
        failures.append("Metal compiler service unavailable")
    if b"iUWPGPU render pipeline success=0" in trace:
        failures.append("render pipeline creation failed")
    if not any(s["nonzero"] for s in streams):
        failures.append("no nonzero output frames")
    if any(s["error"] for s in streams):
        failures.append("RemoteIO error")
    if [s["submitted"] for s in streams] != [int(n) for n, _ in played]:
        failures.append("WASAPI submission mismatch or missing clock record")
    elif any(int(n) and not int(p) for n, p in played):
        failures.append("WASAPI clock did not advance")
    formats = re.findall(rb"audio WASAPI rate=(\d+) capacity=(\d+) clock_hz=(\d+)", trace)
    queues = re.findall(rb"audio WASAPI writes=(\d+) empty_before_refill=(\d+) mean_padding_frames=([\d.]+) target=(\d+)", trace)
    if len(streams) == len(formats) == len(queues):
        for stream, (rate, capacity, _), (writes, empty, padding, target) in zip(streams, formats, queues):
            stream.update(rate=int(rate), capacity=int(capacity), final_target=int(target), writes=int(writes),
                          empty_before_refill=int(empty), mean_padding_ms=round(float(padding) * 1000 / int(rate), 3))
    return dict(exit_code=rc, failures=failures, audio=streams, taps=taps, sampled_presentations=len(presented),
                captured_drawable=drawable, frame_size=frame.size if frame else None,
                sampled_source_requests=trace.count(b"iUWPGPU library source "),
                sampled_binary_requests=trace.count(b"iUWPGPU library data "),
                sampled_pipelines_created=trace.count(b"iUWPGPU render pipeline success=1"))


def main():
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "iNT"))
    from tools import ipa as launcher

    parser = argparse.ArgumentParser(description=__doc__)
    for path in ("library", "sysroot", "dll", "evidence"):
        parser.add_argument("--" + path, type=Path, required=True)
    parser.add_argument("--guest-model", type=str.strip, required=True)
    parser.add_argument("--frames", type=int, default=8)
    parser.add_argument("--tap-at", nargs=2, metavar=("DRAWABLE", "X,Y"), action="append", default=[],
                        help="tap at this input-ready frame (pending input pauses counting), repeat in ascending order")
    parser.add_argument("--timeout-ms", type=launcher.frame_count, default=90000)
    parser.add_argument("--display", default="1280x720")
    parser.add_argument("--network", choices=launcher.NETWORK_MODES, default="off")
    parser.add_argument("identifier")
    args = parser.parse_args()
    if args.frames < 1 or not args.guest_model:
        parser.error("a positive frame count and guest model are required")
    try:
        steps = capture_steps(args.frames, args.tap_at)
    except ValueError as error:
        parser.error(str(error))
    system = plistlib.loads((args.sysroot / "System/Library/CoreServices/SystemVersion.plist").read_bytes())
    report = experiment_metadata(dict(version=system["ProductVersion"], build=system["ProductBuildVersion"]),
                                 args.guest_model)
    _, folder = launcher.installation(launcher.location(args.library, args.identifier), args.identifier)
    info = plistlib.loads((folder / "Info.plist").read_bytes())
    report.update(identifier=args.identifier, version=info.get("CFBundleShortVersionString"),
                  build=info.get("CFBundleVersion"), wait_frames=args.frames, network=args.network,
                  low_latency_requested=os.environ.get("IUWP_AUDIO_LOW_LATENCY") == "1")
    env = dict(os.environ, IUWP_METAL="1", WSM_REIMS_DLL=str(args.dll.resolve(strict=True)))
    args.evidence.mkdir(parents=True, exist_ok=False)
    capture, log = args.evidence / "capture.bmp", args.evidence / "trace.log"
    command = [sys.executable, launcher.__file__, "--library", args.library, "run", "--sysroot", args.sysroot,
               "--frame", capture, "--metal-frames-only", *steps, "--close-after-frame", "--uikit",
               "--network", args.network, "--display", args.display, "--timeout-ms", str(args.timeout_ms),
               "--instruction-limit", "200000000000", "--trace", args.identifier]
    with log.open("wb") as output:
        rc = subprocess.call(command, env=env, stdout=output, stderr=subprocess.STDOUT)
    frame = None
    if capture.is_file():
        with Image.open(capture, formats=["BMP"]) as image:
            frame = image.convert("RGB")
        metadata = PngInfo()
        metadata.add_text("WSApple experiment", json.dumps(report))
        frame.save(args.evidence / "frame.png", pnginfo=metadata)
    report.update(inspect_run(log.read_bytes(), frame, rc, args.frames + 1))
    if not delivered_in_order(report, args.tap_at, args.frames):
        report["failures"].append("requested tap delivery or frame waits were not observed")
    result = json.dumps(report, indent=2)
    (args.evidence / "report.json").write_text(result + "\n", encoding="utf-8")
    print(result)
    return int(bool(report["failures"]))


if __name__ == "__main__":
    sys.exit(main())
