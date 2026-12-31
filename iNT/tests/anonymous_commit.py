"""Compare Windows private commit for two translated hosts running anonymous_commit.c."""
import argparse
import ctypes
from ctypes import wintypes
import subprocess
import time
from pathlib import Path


def measure(host, sysroot, image):
    # PROCESS_MEMORY_COUNTERS_EX ends with PrivateUsage.
    class Usage(ctypes.Structure):
        _fields_ = [("cb", wintypes.DWORD), ("faults", wintypes.DWORD),
                    ("counters", ctypes.c_size_t * 9)]

    with subprocess.Popen([host, "--timeout-ms", "30000", "--sysroot", sysroot, image],
                          stdout=subprocess.PIPE) as proc:
        values = []
        for stage in b"012345":
            if proc.stdout.read(1) != bytes([stage]):
                raise RuntimeError(f"guest did not reach stage {chr(stage)} (exit {proc.poll()})")
            time.sleep(0.05)
            usage = Usage()
            usage.cb = ctypes.sizeof(usage)
            if not ctypes.windll.psapi.GetProcessMemoryInfo(wintypes.HANDLE(proc._handle),
                                                           ctypes.byref(usage), usage.cb):
                raise ctypes.WinError()
            values.append(usage.counters[-1])
        if proc.wait(timeout=30) or proc.stdout.read():
            raise RuntimeError(f"unexpected output or guest exit {proc.returncode}")
    return [round((x - values[0]) / 1048576, 3) for x in values]


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    for name in ("baseline", "candidate", "sysroot", "image"):
        cli.add_argument(name, type=Path)
    args = cli.parse_args()
    print("host,initial,reserved,one_percent,quarter,full,released", flush=True)
    for host in (args.baseline, args.candidate, args.candidate, args.baseline):
        print(host.name, *measure(host.resolve(), args.sysroot.resolve(), args.image.resolve()),
              sep=",", flush=True)
