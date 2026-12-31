# SPDX-License-Identifier: GPL-3.0-only
"""Time fresh x64 Windows iOS guest hosts on individual logical processors."""
import argparse
from contextlib import contextmanager
import csv
import ctypes as ct
from ctypes import wintypes as wt
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from unicorn_dispatch_guest import GUESTS, tap_command

if sys.platform != "win32" or ct.sizeof(ct.c_void_p) != 8:
    raise SystemExit("Run with x64 Windows Python")

kernel = ct.WinDLL("kernel32", use_last_error=True)
Mask = ct.c_size_t
U64 = ct.c_ulonglong


def bind(name, result, *args):
    fn = getattr(kernel, name)
    fn.argtypes = args
    fn.restype = result
    return fn


current = bind("GetCurrentProcess", wt.HANDLE)()
get_affinity = bind("GetProcessAffinityMask", wt.BOOL, wt.HANDLE, ct.POINTER(Mask), ct.POINTER(Mask))
set_affinity = bind("SetProcessAffinityMask", wt.BOOL, wt.HANDLE, Mask)
get_cycles = bind("QueryProcessCycleTime", wt.BOOL, wt.HANDLE, ct.POINTER(U64))
get_times = bind("GetProcessTimes", wt.BOOL, wt.HANDLE, *([ct.POINTER(U64)] * 4))
create_mutex = bind("CreateMutexW", wt.HANDLE, wt.LPVOID, wt.BOOL, wt.LPCWSTR)
wait = bind("WaitForSingleObject", wt.DWORD, wt.HANDLE, wt.DWORD)
release = bind("ReleaseMutex", wt.BOOL, wt.HANDLE)
close = bind("CloseHandle", wt.BOOL, wt.HANDLE)


def check(value):
    if not value:
        raise ct.WinError(ct.get_last_error())
    return value


@contextmanager
def exclusive():
    mutex = check(create_mutex(None, False, r"Local\WSAppleCpuAB94d840c"))
    try:
        while (status := wait(mutex, 500)) == 258:  # WAIT_TIMEOUT, allow Ctrl+C
            pass
        if status not in (0, 0x80):  # normal acquisition or abandoned owner
            raise ct.WinError(ct.get_last_error())
        try:
            yield
        finally:
            check(release(mutex))
    finally:
        check(close(mutex))


def affinity(handle):
    mask, system = Mask(), Mask()
    check(get_affinity(handle, ct.byref(mask), ct.byref(system)))
    return mask.value


@contextmanager
def pinned(cpu):
    saved = affinity(current)
    target = 1 << cpu
    if not saved & target:
        raise RuntimeError(f"CPU {cpu} outside current mask {saved:#x}")
    check(set_affinity(current, target))
    try:
        if affinity(current) != target:
            raise RuntimeError(f"Could not pin parent to CPU {cpu}")
        yield target
    finally:
        check(set_affinity(current, saved))
        if affinity(current) != saved:
            raise RuntimeError(f"Could not restore mask {saved:#x}")


def measure(cmd, cpu, env, timeout, diagnostic=False):
    # A child inherits its parent's affinity from its very first instruction.
    # Keep the parent blocked in communicate during the timed guest run.
    with pinned(cpu) as target:
        start = time.perf_counter_ns()
        with subprocess.Popen(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as p:
            try:
                mask = affinity(p._handle)
                if mask != target:
                    raise RuntimeError(f"Child mask {mask:#x}, expected {target:#x}")
                stdout, stderr = p.communicate(timeout=timeout)
                wall = time.perf_counter_ns() - start
            except BaseException:
                p.kill()
                p.communicate()
                raise
            cycles = U64()
            check(get_cycles(p._handle, ct.byref(cycles)))
            # FILETIMEs are unsigned 64-bit counts of 100 ns intervals.
            created, exited, kernel_time, user_time = (U64() for _ in range(4))
            check(get_times(p._handle, ct.byref(created), ct.byref(exited),
                            ct.byref(kernel_time), ct.byref(user_time)))
    if p.returncode or (stderr and not diagnostic) or not cycles.value:
        raise RuntimeError((cmd[0], cpu, p.returncode, stdout[:500], stderr[:500], cycles.value))
    if diagnostic:
        return stdout, stderr.decode("utf8").splitlines()
    k, u = kernel_time.value, user_time.value
    return stdout, [wall / 1e6, (k + u) / 10000, cycles.value, k / 10000, u / 10000, hex(mask)]


def sample(host, args, guest, cpu, env, diagnostic=False):
    argv, expected = GUESTS[guest]
    with tempfile.TemporaryDirectory() as home:
        root = Path(home)
        if guest == "taplamp":
            cmd = tap_command(host, args.guests, args.sysroot, root)
        else:
            cmd = [host, "--sysroot", args.sysroot, "--home", root, "--timeout-ms", "45000",
                   args.guests / guest, *argv]
        stdout, metrics = measure(cmd, cpu, env, args.timeout, diagnostic)
        if stdout != expected:
            raise ValueError((guest, host, cpu, stdout[:500], expected))
        if guest == "taplamp":
            from PIL import Image
            with Image.open(root / "frame.bmp", formats=["BMP"]) as image:
                if image.size != (320, 480) or image.getpixel((80, 120)) != (255, 255, 0):
                    raise ValueError("Expected the lit lamp")
        return metrics


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    for key in ("baseline", "candidate", "guests", "sysroot", "output"):
        cli.add_argument(key, type=Path)
    cli.add_argument("--cpus", required=True, nargs="+", type=int,
                     help="Distinct zero-based logical CPU numbers in the current processor group")
    cli.add_argument("--cases", choices=GUESTS, nargs="+", default=list(GUESTS))
    cli.add_argument("--pairs", type=int, default=6, help="Timed pairs per CPU and guest")
    cli.add_argument("--warmup", type=int, default=0, help="Recorded warmup pairs per CPU and guest")
    cli.add_argument("--timeout", type=int, default=60, help="Per-process timeout in seconds")
    args = cli.parse_args()
    if args.pairs < 1 or args.warmup < 0 or args.timeout < 1:
        cli.error("Use positive pairs and timeout and nonnegative warmup")
    if len(set(args.cpus)) != len(args.cpus) or len(set(args.cases)) != len(args.cases):
        cli.error("Specify each CPU and guest once")
    mask = affinity(current)
    if any(cpu < 0 or cpu >= 64 or not (mask & (1 << cpu)) for cpu in args.cpus):
        cli.error(f"CPUs must belong to the current process mask {mask:#x}")
    hosts = {"A": args.baseline.resolve(strict=True), "B": args.candidate.resolve(strict=True)}
    args.guests = args.guests.resolve(strict=True)
    args.sysroot = args.sysroot.resolve(strict=True)
    env = {k: v for k, v in os.environ.items()
           if not k.upper().startswith(("IUWP_PROFILE_", "IUWP_BOOT_ROUTE_"))
           and k.upper() != "IUWP_BOOT_METRICS"}
    with exclusive(), args.output.open("x", newline="", encoding="utf-8") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow(["guest", "phase", "cpu", "pair", "order", "side", "wall_ms", "cpu_ms",
                         "process_cycles", "kernel_ms", "user_ms", "affinity_mask"])
        for phase, count in (("warmup", args.warmup), ("timing", args.pairs)):
            for i in range(count):
                # Complete each round across cores before revisiting a core.
                for j, cpu in enumerate(args.cpus):
                    for k, guest in enumerate(args.cases):
                        order = "BA" if (i + j + k) % 2 else "AB"
                        for side in order:
                            row = sample(hosts[side], args, guest, cpu, env)
                            writer.writerow([guest, phase, cpu, i + 1, order, side, *row])
                            stream.flush()
                print(phase, i + 1, "/", count, flush=True)


if __name__ == "__main__":
    main()
