"""Sample per-process WDDM engine running time without vendor utilities."""
import argparse
import ctypes as ct
import json
from pathlib import Path
import statistics
from ctypes import wintypes as wt
import time


class Raw(ct.Structure):
    _fields_ = [("status", wt.DWORD), ("timestamp", wt.FILETIME), ("value", ct.c_longlong),
                ("second", ct.c_longlong), ("multi", wt.DWORD)]


class Item(ct.Structure):
    _fields_ = [("name", wt.LPWSTR), ("raw", Raw)]


class EngineTimes:
    def __init__(self, pid):
        self.prefix = f"pid_{pid}_"
        self.api = ct.WinDLL("pdh")
        self.query, self.counter = wt.HANDLE(), wt.HANDLE()
        self.check(self.api.PdhOpenQueryW(None, 0, ct.byref(self.query)))
        try:
            self.check(self.api.PdhAddEnglishCounterW(self.query, r"\GPU Engine(*)\Running Time",
                                                      0, ct.byref(self.counter)))
        except Exception:
            self.close()
            raise

    @staticmethod
    def check(status):
        if status:
            raise OSError(f"PDH status {status & 0xffffffff:#x}")

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def close(self):
        if self.query:
            self.api.PdhCloseQuery(self.query)
            self.query = None

    def sample(self):
        self.check(self.api.PdhCollectQueryData(self.query))
        size, count = wt.DWORD(), wt.DWORD()
        for _ in range(4):
            buffer = ct.create_string_buffer(size.value) if size.value else None
            status = self.api.PdhGetRawCounterArrayW(self.counter, ct.byref(size), ct.byref(count), buffer)
            if status & 0xffffffff == 0x800007d2:
                continue
            self.check(status)
            items = ct.cast(buffer, ct.POINTER(Item))
            return {items[i].name[len(self.prefix):]: items[i].raw.value
                    for i in range(count.value) if items[i].name.startswith(self.prefix)
                    and items[i].raw.status in (0, 1)}
        raise RuntimeError("GPU engine set kept changing")


def record(pid, output, seconds, frame=lambda: None):
    """Keep one query open and sample the same PID on one-second deadlines."""
    with EngineTimes(pid) as query, output.open("x", encoding="utf-8") as out:
        start = time.perf_counter()
        for i in range(seconds + 1):
            time.sleep(max(0, start + i - time.perf_counter()))
            values = query.sample()
            print(json.dumps([time.perf_counter()-start, frame(), values]), file=out, flush=True)


def summarize(records):
    """Delta 100 ns WDDM ticks per engine. Independent engines can overlap."""
    if len(records) < 2:
        raise ValueError("At least two samples are required")
    buckets = {}
    for (start, _, before), (stop, _, after) in zip(records, records[1:]):
        if stop <= start:
            raise ValueError("Sample times must increase")
        for name in before.keys() & after.keys():
            delta = after[name] - before[name]
            if delta >= 0:
                buckets.setdefault(name, []).append((stop-start, delta/1e7))
    if not buckets:
        raise ValueError("No continuous GPU engine counters for the selected process")
    result = {}
    for name, samples in sorted(buckets.items()):
        elapsed = sum(t for t, _ in samples)
        busy = sum(b for _, b in samples)
        pct = [100*b/t for t, b in samples]
        result[name] = dict(seconds=elapsed, busy_ms=busy*1000, busy_pct=100*busy/elapsed,
                            median_pct=statistics.median(pct), peak_pct=max(pct), intervals=len(samples))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="new JSONL file, or existing file for offline analysis")
    parser.add_argument("--pid", type=int, help="running Windows host process")
    parser.add_argument("--seconds", type=int, default=60)
    args = parser.parse_args()
    if args.pid is not None:
        if args.pid <= 0 or args.seconds <= 0:
            parser.error("Expected a positive process ID and duration")
        record(args.pid, args.output, args.seconds)
    samples = [json.loads(line) for line in args.output.read_text(encoding="utf-8").splitlines()]
    print(json.dumps(summarize(samples), indent=2))


if __name__ == "__main__":
    main()
