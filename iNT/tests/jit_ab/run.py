"""Serial, isolated full-service iOS boots with Windows process accounting."""
import argparse
import ctypes as c
from ctypes import wintypes as w
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import time
from contextlib import contextmanager
from datetime import datetime

kernel = c.WinDLL("kernel32", use_last_error=True)
psapi = c.WinDLL("psapi", use_last_error=True)
U64 = c.c_uint64
P = c.c_void_p
Z = c.c_size_t


def fn(lib, name, result, *args):
    f = getattr(lib, name)
    f.argtypes = args
    f.restype = result
    return f


class Entry(c.Structure):
    _fields_ = [("size", w.DWORD), ("usage", w.DWORD), ("pid", w.DWORD),
                ("heap", Z), ("module", w.DWORD), ("threads", w.DWORD),
                ("parent", w.DWORD), ("priority", w.LONG), ("flags", w.DWORD),
                ("name", c.c_wchar * 260)]


class Memory(c.Structure):
    _fields_ = [("size", w.DWORD), ("faults", w.DWORD), ("peak", Z),
                ("resident", Z), ("quotas", Z * 6), ("private", Z)]


class Performance(c.Structure):
    _fields_ = [("size", w.DWORD), ("commit", Z), ("limit", Z), ("peak", Z),
                ("physical", Z), ("free", Z), ("cache", Z), ("kernel", Z),
                ("paged", Z), ("nonpaged", Z), ("page", Z), ("counts", w.DWORD * 3)]


snap = fn(kernel, "CreateToolhelp32Snapshot", P, w.DWORD, w.DWORD)
first = fn(kernel, "Process32FirstW", w.BOOL, P, P)
advance = fn(kernel, "Process32NextW", w.BOOL, P, P)
close = fn(kernel, "CloseHandle", w.BOOL, P)
image_path = fn(kernel, "QueryFullProcessImageNameW", w.BOOL, P, w.DWORD, P, P)
opener = fn(kernel, "OpenProcess", P, w.DWORD, w.BOOL, w.DWORD)
times = fn(kernel, "GetProcessTimes", w.BOOL, P, P, P, P, P)
cycles = fn(kernel, "QueryProcessCycleTime", w.BOOL, P, P)
memory = fn(psapi, "GetProcessMemoryInfo", w.BOOL, P, P, w.DWORD)
performance = fn(psapi, "GetPerformanceInfo", w.BOOL, P, w.DWORD)
system = fn(kernel, "GetSystemTimes", w.BOOL, P, P, P)
tick = fn(kernel, "GetTickCount64", U64)
cpu_sets = fn(kernel, "GetSystemCpuSetInformation", w.BOOL, P, w.DWORD, P, P, w.DWORD)
create_mutex = fn(kernel, "CreateMutexW", P, P, w.BOOL, w.LPCWSTR)
wait = fn(kernel, "WaitForSingleObject", w.DWORD, P, w.DWORD)
release = fn(kernel, "ReleaseMutex", w.BOOL, P)


def now():
    return datetime.now().astimezone().isoformat(timespec="seconds")


def log(*message):
    print(now(), *message, flush=True)


@contextmanager
def locked():
    h = create_mutex(None, False, r"Local\WSAppleCpuAB94d840c")
    if not h or wait(h, 0xffffffff) not in (0, 128):
        raise c.WinError(c.get_last_error())
    try:
        yield
    finally:
        release(h)
        close(h)


def topology():
    size = w.DWORD()
    cpu_sets(None, 0, c.byref(size), None, 0)
    data = c.create_string_buffer(size.value)
    if not cpu_sets(data, size, c.byref(size), None, 0):
        raise c.WinError(c.get_last_error())
    i = 0
    classes = {}
    while i < size.value:
        n, kind = struct.unpack_from("<II", data, i)
        if not kind:
            cpu, core, _, _, rank = struct.unpack_from("<5B", data, i + 14)
            classes[cpu] = rank
        i += n
    return classes


def sample(host=None):
    idle, k, u = U64(), U64(), U64()
    perf = Performance()
    if not system(c.byref(idle), c.byref(k), c.byref(u)) or not performance(
            c.byref(perf), c.sizeof(perf)):
        raise c.WinError(c.get_last_error())
    d = dict(tick=tick(), idle=idle.value, total=k.value + u.value,
             headroom=(perf.limit - perf.commit) * perf.page >> 20,
             available=perf.free * perf.page >> 20, other=0, workers={})
    h = snap(2, 0)
    if h == P(-1).value:
        raise c.WinError(c.get_last_error())
    e = Entry()
    e.size = c.sizeof(e)
    try:
        ok = first(h, c.byref(e))
        while ok:
            if e.name.lower() in {"iuwp.exe", "first-final.exe"}:
                d["other"] += 1
                p = opener(0x1010, False, e.pid) if host else None
                if p:
                    try:
                        path = c.create_unicode_buffer(1024)
                        n = w.DWORD(1024)
                        if image_path(p, 0, path, c.byref(n)) and Path(path.value) == host:
                            d["other"] -= 1
                            created, end, kernel_ms, user_ms, clock = (U64() for _ in range(5))
                            m = Memory()
                            m.size = c.sizeof(m)
                            if (times(p, c.byref(created), c.byref(end), c.byref(kernel_ms),
                                      c.byref(user_ms)) and cycles(p, c.byref(clock))):
                                memory(p, c.byref(m), c.sizeof(m))
                                d["workers"][str(e.pid)] = [
                                    created.value, kernel_ms.value + user_ms.value,
                                    clock.value, m.private >> 10, m.resident >> 10]
                    finally:
                        close(p)
            ok = advance(h, c.byref(e))
    finally:
        close(h)
    return d


def other_boot():
    # A test host may be renamed. Inspect only active system boot command lines.
    check = r"""$ErrorActionPreference='Stop'
    $boot = Get-CimInstance Win32_Process | Where-Object {
        $_.ProcessId -ne $PID -and $_.CommandLine -match '\s--boot\s' -and
        $_.CommandLine -match '\s--system-data\s' -and $_.CommandLine -match '\s--sysroot\s'
    }
    @($boot).Count"""
    result = subprocess.check_output(["pwsh", "-NoProfile", "-NonInteractive", "-Command", check],
                                     creationflags=subprocess.CREATE_NO_WINDOW)
    return int(result.strip()) > 0


def ready(min_available=8500):
    while True:
        a = sample()
        if a["other"] or a["headroom"] < 7500 or a["available"] < min_available:
            log("Waiting for isolated boot", a)
            time.sleep(25)
            continue
        if other_boot():
            log("Another system boot is active")
            time.sleep(30)
            continue
        time.sleep(5)
        b = sample()
        load = 1 - (b["idle"] - a["idle"]) / (b["total"] - a["total"])
        if not b["other"] and b["headroom"] >= 7500 and b["available"] >= min_available and load < .45 and not other_boot():
            return round(load * 100, 1)
        log("Waiting for background CPU", round(load * 100, 1))
        time.sleep(10)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(args, tag):
    j = int(tag[0])
    trial = tag[1] == "b"
    variant = 0 if j == 1 and not trial else j
    folder = args.output / tag
    folder.mkdir()
    exe = folder / "iuwp.exe"
    counters = folder / "counters"
    counters.mkdir()
    host = args.build / str(variant) / "iuwp.exe"
    if args.directory_host and trial:
        host = args.directory_host
    shutil.copy2(host, exe)
    shutil.copy2(args.build / "iuwp_phase3.dll", folder)
    shutil.copytree(args.build / "Runtime", folder / "Runtime")
    evidence = folder / "boot"
    env = {k: v for k, v in os.environ.items()
           if not k.upper().startswith(("IUWP_", "WSM_"))}
    env.update(IUWP_BOOT_NATIVE_BODIES="1", IUWP_DYLD_PREWARM=str(args.build / "history"))
    # Pin peer publication so other experiments retain their launchd-only baseline.
    env["IUWP_BOOT_NATIVE_PRODUCERS"] = "1" if j == 2 and (args.directory_host or trial) else "0"
    if j == 4:
        env["IUWP_JIT_PRECISE"] = str(int(trial))
    command = [sys.executable, "-B", args.tree / "iNT/tests/phase5a.py", args.sysroot,
               "--host", exe, "--evidence-dir", evidence, "--boot-process-limit", str(args.slots),
               "--service-profile", args.profile, "--boot-mode", "skip-setup", "--prepare-user-dirs",
               "--prepare-log-dirs", "--boot-metrics", "--timeout-ms", str(args.seconds * 1000),
               "--instruction-limit", "60000000000", "--network", "off", "--display", "390x844@3",
               "--idle-exit"]
    if args.gpu:
        env["WSM_REIMS_DLL"] = str(args.gpu)
    meta = dict(tag=tag, sha=digest(exe), bridge=digest(folder / "iuwp_phase3.dll"),
                efficiency=topology(), variant=variant, profile=args.profile, limit=args.seconds,
                slots=args.slots, gpu=bool(args.gpu))
    if args.directory_host:
        command.remove("--boot-metrics")
        env["IUWP_PROFILE_TRANSLATION"] = "1"
        meta.update(directory=trial, producers=env["IUWP_BOOT_NATIVE_PRODUCERS"],
                    gpu_sha=digest(args.gpu), trace=True)
    free = shutil.disk_usage(folder).free
    if free < 12000 * 2**20:
        raise RuntimeError(f"Only {free >> 20} MiB free before {tag}")
    if args.seed:
        from volume import clone
        if args.profile != "idroid":
            raise ValueError("The stock volume is an iDroid profile")
        ready(args.min_available)
        target = folder / ("v" * (len(str(args.seed)) - len(str(folder)) - 1))
        if len(str(target)) != len(str(args.seed)):
            raise ValueError("Shorten the output directory for equal length data paths")
        meta["seed"] = digest(args.seed / ".iuwp-boot-memory.bin")
        log("Staging private volume", tag)
        meta["live_records"] = clone(args.seed, target)
        if meta["seed"] != digest(args.seed / ".iuwp-boot-memory.bin"):
            raise RuntimeError("Seed volume changed")
        i = command.index("--boot-mode")
        command[i:i+4] = ["--boot-mode", "reuse-data", "--data-dir", target]
        env["PYTHONHASHSEED"] = "1"
    if args.divisor != 1:
        command.extend(["--boot-clock-divisor", str(args.divisor)])
    meta["divisor"] = args.divisor
    meta["preload"] = ready(args.min_available)
    meta["diskBeforeMiB"] = shutil.disk_usage(folder).free >> 20
    if meta["diskBeforeMiB"] < 12000:
        raise RuntimeError("Not enough disk after waiting")
    meta["started"] = now()
    meta["tick"] = tick()
    log("Starting", tag, meta)
    with (folder / "collector.log").open("wb") as log_file, (folder / "host.jsonl").open("w") as out:
        child = subprocess.Popen(command, env=env, stdout=log_file, stderr=subprocess.STDOUT,
                                 cwd=args.tree)
        while True:
            row = sample(exe)
            row["diskMiB"] = shutil.disk_usage(folder).free >> 20
            print(json.dumps(row, separators=(",", ":")), file=out, flush=True)
            if row["workers"] and "first" not in meta:
                meta["first"] = row["tick"]
            if "panel" not in meta and (evidence / "panel.bmp").is_file():
                meta["panel"] = row["tick"]
                log("Panel file", tag, row["tick"] - meta["tick"])
            if child.poll() is not None:
                break
            time.sleep(1.5)
    meta.update(diskAfterMiB=shutil.disk_usage(folder).free >> 20, collector=child.returncode, ended=now(), end=tick())
    report_path = evidence / "phase5a.json"
    if report_path.exists():
        report = json.loads(report_path.read_text(encoding="utf-8-sig"))
        meta.update(code=report.get("runtimeExitCode"), timing=report.get("timing"),
                    error=report.get("error"), images=report.get("targetImagesVerified"))
    (folder / "run.json").write_text(json.dumps(meta, indent=2))
    log("Finished", tag, meta)
    if not any(counters.glob("*.bin")) or meta.get("code") not in (0, 125):
        raise RuntimeError(f"Inspect {folder} before continuing")
    time.sleep(4)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    for flag in ("build", "tree", "output", "sysroot"):
        parser.add_argument("--" + flag, required=True, type=lambda s: Path(s).resolve())
    parser.add_argument("--seed", type=lambda s: Path(s).resolve())
    parser.add_argument("--directory-host", type=lambda s: Path(s).resolve(),
                        help="JIT 2 B executable for a traced iDroid directory comparison")
    parser.add_argument("--min-available", type=int, default=8500, help="minimum available RAM in MiB")
    parser.add_argument("--divisor", type=int, default=1)
    parser.add_argument("--gpu", type=lambda s: Path(s).resolve())
    parser.add_argument("--seconds", type=int, default=180)
    parser.add_argument("--slots", type=int, default=144)
    parser.add_argument("--profile", choices=["full", "idroid"], default="full")
    parser.add_argument("tags", nargs="+")
    args = parser.parse_args()
    if args.directory_host:
        if (args.profile != "idroid" or not args.gpu or not args.seed or
                any(not tag.startswith("2") for tag in args.tags)):
            parser.error("Directory trials require JIT 2, iDroid, a seed volume and the GPU bridge")
        with (args.seed / ".iuwp-boot-memory.bin").open("rb") as f:
            header = f.read(12)
        if header[:8] != b"IUWPBM01" or not 2 <= int.from_bytes(header[8:], "little") <= 8:
            parser.error("Incompatible volume for the JIT 2 host")
        if digest(args.directory_host) == digest(args.build / "2/iuwp.exe"):
            parser.error("Directory trials need distinct baseline and candidate hosts")
    args.output.mkdir(parents=True, exist_ok=True)
    with locked():
        for tag in args.tags:
            if len(tag) < 2 or tag[0] not in "124" or tag[1] not in "ab" or not tag.isalnum():
                parser.error("Expected a unique JIT arm name such as 1a")
            run(args, tag)
