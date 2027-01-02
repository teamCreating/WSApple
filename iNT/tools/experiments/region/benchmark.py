# SPDX-License-Identifier: GPL-3.0-only
"""Three-host, clean-home Application Mode runs. Supply an independently checked RGB digest."""
import argparse
import csv
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from time import perf_counter_ns

from PIL import Image

LAUNCHER = Path(__file__).resolve().parents[2] / "ipa.py"
ORDERS = ("URW", "RWU", "WUR", "WRU", "UWR", "RUW")
COUNTERS = re.compile(rb"^iNTRegion compiled=(\d+) taken=(\d+) fused=(\d+)\r?$", re.M)


def run(args, host, key):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        cli = [sys.executable, "-B", LAUNCHER, "--library", root / "apps"]
        install = subprocess.run([*cli, "install", args.ipa], capture_output=True, timeout=90, check=True)
        bundle = install.stdout.decode().strip()
        frame = root / "end.bmp"
        cmd = [*cli, "run", "--host", host, "--network", "off", "--timeout-ms", "120000",
               "--instruction-limit", "10000000000", "--uikit", "--sysroot", args.sysroot,
               "--no-notifyd", "--no-pasteboard", "--display", args.display, "--frame", frame]
        for xy in args.tap:
            cmd += ["--tap", xy]
        env = os.environ.copy()
        env.pop("IUWP_REGION_STATS", None)
        if args.diagnostic and key == "R":
            env["IUWP_REGION_STATS"] = "1"
        start = perf_counter_ns()
        p = subprocess.run([*cmd, bundle], env=env, capture_output=True, timeout=150)
        ms = (perf_counter_ns() - start) / 1e6
        if p.returncode or p.stdout:
            raise RuntimeError(f"{key} exit={p.returncode} stdout={p.stdout[:200]!r} stderr={p.stderr[-500:]!r}")
        counts = COUNTERS.findall(p.stderr)
        if args.diagnostic and key == "R":
            if not counts or not sum(int(c[2]) for c in counts):
                raise ValueError("No executed region in this guest")
        elif counts:
            raise ValueError("Unexpected diagnostics on a timed host")
        # Surface the two guest warnings observed on all three hosts. Keep
        # other messages visible and fail the run if they change.
        warnings = COUNTERS.sub(b"", p.stderr).strip()
        scene = re.compile(rb"[^\n]*Error writing archived restorable state: [^\n]*\n"
                           rb" +Folder\r?\n\), NSFilePath=/Data/Library/Saved Application State/[^\n]*"
                           rb"Permission denied[^\n]*")
        warnings, state = scene.subn(b"", warnings)
        warnings, font = re.subn(rb"[^\n]*Requested font not available [^\n]*fallback to LastResort\.", b"", warnings)
        if warnings.strip():
            raise RuntimeError(f"Unexpected diagnostic on {key}: {warnings[:350]!r}")
        with Image.open(frame) as img:
            rgb = img.convert("RGB")
        digest = hashlib.sha256(rgb.tobytes()).hexdigest()
        if rgb.size != tuple(map(int, args.display.split("x"))) or digest != args.rgb:
            raise ValueError(f"{key} unexpected RGB {rgb.size}, {digest}")
        counters = [sum(map(int, col)) for col in zip(*counts)] if counts else [""] * 3
        return [bundle, "" if args.diagnostic else f"{ms:.6f}", digest, state, font, *counters]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for field in ("unicorn", "region", "wsm", "sysroot", "ipa"):
        parser.add_argument("--" + field, type=Path, required=True)
    parser.add_argument("--tap", action="append", default=[])
    parser.add_argument("--display", default="390x844")
    parser.add_argument("--rgb", required=True, help="expected SHA-256 of the verified final RGB pixels")
    parser.add_argument("--diagnostic", action="store_true", help="one untimed pass, require an executed X1 region")
    args = parser.parse_args()
    hosts = {k: path.resolve(strict=True) for k, path in zip("URW", (args.unicorn, args.region, args.wsm))}
    if len(set(hosts.values())) != 3:
        parser.error("use three distinct hosts")
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(["round", "position", "host", "bundle", "ms", "rgb_sha256", "state_warnings",
                     "font_warnings", "compiled", "taken", "fused"])
    for group, order in enumerate(ORDERS[:1] if args.diagnostic else ORDERS, 1):
        for pos, key in enumerate(order, 1):
            writer.writerow([group, pos, key, *run(args, hosts[key], key)])
            sys.stdout.flush()


if __name__ == "__main__":
    main()
