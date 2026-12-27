# SPDX-License-Identifier: GPL-3.0-or-later
"""Time fresh iOS processes. Keep firmware verification, boot and UIKit clocks separate."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import platform
import statistics
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
TESTS = ROOT / "iNT/tests"


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def process_cpu_ms(handle):
    """Kernel and user time of the benchmark child at the observation point."""
    import ctypes as ct
    times = [ct.c_uint64() for _ in range(4)]
    query = ct.WinDLL("kernel32", use_last_error=True).GetProcessTimes
    if not query(ct.c_void_p(handle), *(ct.byref(t) for t in times)):
        raise ct.WinError(ct.get_last_error())
    return (times[2].value + times[3].value) / 10000


def first_submit(lines, *, dispatch=False):
    for line in lines:
        if line.startswith(b"iNTCpuPhase submitted "):
            fields = tuple(map(int, line.split()[2:]))
            if len(fields) != (23 if dispatch else 8) or min(fields) < 0:
                raise ValueError("unexpected CPU phase counters")
            total, emu, translate, intr, sched, waits, blocks, unwound = fields[:8]
            if not (0 < total and translate + intr <= emu <= total and waits <= sched <= total):
                raise ValueError("invalid CPU phase counters")
            row = dict(guest_ms=total / 1e6, translation_ms=translate / 1e6,
                       execution_ms=(emu - translate - intr) / 1e6, interrupt_ms=intr / 1e6,
                       scheduler_ms=sched / 1e6, wait_ms=waits / 1e6, blocks=blocks, unwound=unwound)
            if dispatch:
                row["dispatch"] = {
                    branch: dict(zip(("fast", "fallback", "exit"), fields[start:start + 3]))
                    for branch, start in zip(("generic", "br", "blr", "ret"), range(8, 20, 3))}
                row["dispatch"].update(zip(("lookups", "misses", "links"), fields[20:]))
            return row
    raise ValueError("missing guest submission")


def verify(args):
    start = time.perf_counter_ns()
    result = subprocess.check_output([args.tool, "verify", "--workspace", args.workspace])
    elapsed = (time.perf_counter_ns() - start) / 1e6
    firmware = json.loads(result)["firmware"]
    if firmware["platform"] != "ios":
        raise ValueError("expected an iOS workspace")
    return dict(verify_ms=elapsed, members=len(firmware["caches"]),
                bytes=sum(c["size"] for c in firmware["caches"]))


def application(args, root, label, identifier, expected):
    from aidoku_benchmark import peak_commit_mib
    from parallel_apps import desktop_window, installed_command, visible
    cmd = installed_command(args, root, label, identifier, getattr(args, label), expected)
    cmd.remove("--trace")
    cmd[1:1] = ["--guest-env", "IUWP_FRAME_TIMING=1"]
    from lifecycle import isolated_desktop
    with isolated_desktop() as desktop:
        start = time.perf_counter_ns()
        with desktop_window(cmd, root / label, desktop=desktop) as window:
            trace = root / label / "stderr.log"
            window.wait(lambda: b"iNTCpuPhase submitted " in trace.read_bytes(),
                        "first guest frame", timeout=60, poll_ms=20)
            # The native loading indicator alone also passes the contrast check.
            cpu = process_cpu_ms(window.process.handle)
            peak = peak_commit_mib(window.process.handle)
            window.wait(lambda: visible(window), "visible content after submit", timeout=10)
            elapsed = (time.perf_counter_ns() - start) / 1e6
            window.close()
            return dict(visible_ms=elapsed, process_cpu_ms=cpu, peak_commit_mib=peak,
                        **first_submit(trace.read_bytes().splitlines(), dispatch=args.profile_dispatch))


def check_boot(report, observed, targets):
    category = report["exitClassification"]["category"]
    if ("error" in report or report["timedOut"] or not report["targetImagesVerified"]
            or not report["launchdVerified"] or set(observed) != set(targets)
            or not (report["exitClassification"]["clean"] or
                    (report["runtimeExitCode"] == 125 and category in {"budget-timeout", "instruction-budget"}))):
        raise RuntimeError(f"boot checkpoint failed: {category}, observed {list(observed)}")
    return dict(images_ms=max(observed.values()), observed_ms=observed,
                runtime_exit=report["runtimeExitCode"], classification=category)


def boot(args, root):
    from phase5a import IMAGE, TARGETS
    folder = root / "boot"
    cmd = [sys.executable, "-X", "utf8", "-B", TESTS / "phase5a.py", args.boot_root,
           "--host", args.host, "--evidence-dir", folder, "--timeout-ms", str(args.boot_ms),
            "--instruction-limit", "3000000000", "--boot-process-limit", "64", "--display", "390x844@3"]
    observed = {}
    offsets = {}
    paths = {path: name for name, path in TARGETS.items()}
    start = time.perf_counter_ns()
    env = os.environ.copy()
    env.pop("IUWP_PROFILE_TRANSLATION", None)
    env.pop("IUWP_PROFILE_DISPATCH", None)
    with subprocess.Popen(cmd, stdout=subprocess.DEVNULL, env=env) as child:
        while True:
            exited = child.poll() is not None
            if len(observed) < len(paths):
                for path in (folder / "workers").glob("*.stderr.log"):
                    with path.open("rb") as f:
                        # A worker can exec its target long after xpcproxy starts.
                        offset = offsets.get(path, 0)
                        if f.seek(0, 2) < offset:
                            offset = 0
                        f.seek(offset)
                        chunk = f.read()
                        size = chunk.rfind(b"\n") + 1
                        offsets[path] = offset + size
                        header = chunk[:size].decode("utf8", "replace")
                    for line in header.splitlines():
                        m = IMAGE.fullmatch(line)
                        if m and m[7] in paths:
                            observed.setdefault(paths[m[7]], (time.perf_counter_ns() - start) / 1e6)
            if exited:
                break
            time.sleep(.05)
    report = json.loads((folder / "phase5a.json").read_text(encoding="utf8"))
    try:
        return check_boot(report, observed, TARGETS)
    except RuntimeError:
        args.output.with_suffix(".failed-boot.json").write_text(json.dumps(report, indent=2), "utf8")
        raise


def run(args, report):
    sys.path.insert(0, str(TESTS))
    cases = {}
    os.environ.pop("IUWP_PROFILE_GUEST", None)
    os.environ.pop("IUWP_PROFILE_FRAMES", None)
    if "verify" in args.groups:
        cases["verify"] = lambda root: verify(args)
    if "app" in args.groups:
        from parallel_apps import verified_releases
        os.environ["IUWP_PROFILE_TRANSLATION"] = "1"
        if args.profile_dispatch:
            os.environ["IUWP_PROFILE_DISPATCH"] = "1"
        else:
            os.environ.pop("IUWP_PROFILE_DISPATCH", None)
        args.sysroot = Path(json.loads((args.workspace / "workspace.json").read_text("utf8"))["firmware"]["system"])
        for fixture in verified_releases("calculator", "filemanager"):
            cases[fixture[0]] = lambda root, spec=fixture: application(args, root, *spec)
    if "boot" in args.groups:
        cases["boot"] = lambda root: boot(args, root)
    for _ in range(args.repeat):
        for name, case in cases.items():
            with tempfile.TemporaryDirectory(prefix="wsapple-startup-") as folder:
                row = case(Path(folder))
                report["samples"].setdefault(name, []).append(row)
                print(name, json.dumps(row), flush=True)
    report["medians"] = {name: {k: statistics.median(r[k] for r in rows)
                                for k in rows[0] if k.endswith("_ms") and isinstance(rows[0][k], (int, float))}
                         for name, rows in report["samples"].items()}


def compare(baseline, candidate):
    if (not baseline["complete"] or not candidate["complete"]
            or baseline["inputs"] != candidate["inputs"]
            or baseline["medians"].keys() != candidate["medians"].keys()):
        raise ValueError("incomplete or incompatible startup evidence")
    changes = {}
    for name, values in candidate["medians"].items():
        key = {"boot": "images_ms", "verify": "verify_ms"}.get(name, "guest_ms")
        changes[name] = 100 * (values[key] / baseline["medians"][name][key] - 1)
    return changes


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("workspace", "host", "tool", "boot-root", "calculator", "filemanager", "output"):
        parser.add_argument("--" + option, type=lambda p: Path(p).resolve(), required=True)
    parser.add_argument("--groups", nargs="+", choices=["boot", "app", "verify"], default=["verify", "app", "boot"])
    parser.add_argument("--repeat", type=int, choices=range(1, 65), default=3)
    parser.add_argument("--boot-ms", type=int, default=60000)
    parser.add_argument("--profile-dispatch", action="store_true",
                        help="instrument indirect branches in a separate application diagnostic run")
    parser.add_argument("--baseline", type=Path)
    parser.add_argument("--max-regression-pct", type=float)
    args = parser.parse_args()
    if args.max_regression_pct is not None and (not args.baseline or args.max_regression_pct < 0):
        parser.error("a regression limit needs a baseline and a nonnegative percentage")
    if args.profile_dispatch and "app" not in args.groups:
        parser.error("--profile-dispatch requires the app group")
    if args.boot_ms <= 0:
        parser.error("--boot-ms must be positive")
    report = dict(at=datetime.now(timezone.utc).isoformat(), windows=platform.platform(),
                  host=digest(args.host), tool=digest(args.tool), boot_ms=args.boot_ms,
                  samples={}, complete=False)
    report["inputs"] = dict(platform=report["windows"], repeat=args.repeat, boot_ms=args.boot_ms,
                            cpu=os.environ.get("PROCESSOR_IDENTIFIER"),
                            manifest=digest(args.workspace / "workspace.json"),
                            boot_root=str(args.boot_root), harness=digest(Path(__file__)))
    if "app" in args.groups:
        report["inputs"].update(profile_dispatch=args.profile_dispatch, calculator=digest(args.calculator), filemanager=digest(args.filemanager),
                                bridge=digest(ROOT / "iNT/build/Runtime/iUWPUIKit.dylib"))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("x", encoding="utf8") as output:
        try:
            run(args, report)
            report["complete"] = True
            if args.baseline:
                change = compare(json.loads(args.baseline.read_text("utf8")), report)
                report["change_pct"] = change
                print("Median change (%)", change)
                limit = args.max_regression_pct
                if limit is not None and any(pct > limit for pct in change.values()):
                    raise SystemExit("startup regression limit exceeded")
        finally:
            json.dump(report, output, indent=2)


if __name__ == "__main__":
    main()
