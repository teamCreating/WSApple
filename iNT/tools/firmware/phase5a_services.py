"""Populate a private copy of a Phase 5A boot root from its matching IPSW."""
import argparse
from collections import defaultdict
from pathlib import Path, PurePosixPath
import plistlib
import subprocess
import tempfile


DATABASE = "System/Library/xpc/launchd.plist"
VERSION = "System/Library/CoreServices/SystemVersion.plist"


def programs(database):
    for key, job in database["LaunchDaemons"].items():
        argv = job.get("ProgramArguments")
        yield key, job.get("Program") or (argv[0] if argv else None)
    for section in ("AppExtensions", "AppRemovalServices"):
        for key, job in database.get(section, {}).items():
            yield key, job["_executablePath"]


def location(program):
    if not isinstance(program, str) or not program.startswith("/") or any(
            c in program for c in "\\:\0"):
        raise ValueError(f"Invalid executable path: {program!r}")
    path = PurePosixPath(program)
    if path.root != "/" or ".." in path.parts or path.as_posix() != program:
        raise ValueError(f"Invalid executable path: {program!r}")
    for name, volume in (("App", "Cryptex1,AppOS"), ("OS", "Cryptex1,SystemOS")):
        mount = f"System/Cryptexes/{name}"
        if program.startswith(f"/{mount}/"):
            return volume, mount, program[len(mount) + 2:]
    return "OS", "", program[1:]


def extract(args, volume, dest, paths, *, required=False):
    command = [str(args.extractor.resolve()), "-device", args.device, "-volume",
               volume, "-paths", "-out", str(dest), str(args.ipsw)]
    if not required:
        command.insert(1, "-available-paths")
    missing = []
    while paths:
        batch = []
        size = len(subprocess.list2cmdline(command))
        for path in paths:
            size += len(path.encode("utf-16-le")) // 2 + 4
            if size >= 30000:
                break
            batch.append(path)
        if not batch:
            raise ValueError("Command exceeds Windows path limit")
        result = subprocess.run(command + batch, capture_output=True, text=True,
                                encoding="utf-8", errors="replace")
        if result.returncode:
            raise RuntimeError(result.stdout[-500:] + result.stderr[-1000:])
        absent = result.stdout.splitlines()
        if not set(absent).issubset(batch):
            raise ValueError(f"Unexpected extractor output: {absent}")
        missing.extend(absent)
        print(f"{volume}: extracted {len(batch) - len(absent)} files", flush=True)
        paths = paths[len(batch):]
    return missing


def populate(args):
    root = args.root.resolve(strict=True)
    with tempfile.TemporaryDirectory() as tmp:
        extract(args, "OS", tmp, [DATABASE, VERSION], required=True)
        for name in (DATABASE, VERSION):
            if (Path(tmp) / name).read_bytes() != (root / name).read_bytes():
                raise ValueError(f"Firmware mismatch: {name}")
    database = plistlib.loads((root / DATABASE).read_bytes())
    groups = defaultdict(set)
    jobs = list(programs(database))
    for key, program in jobs:
        volume, mount, relative = location(program)
        dest = root / mount / relative
        if not dest.resolve().is_relative_to(root):
            raise ValueError(f"Path outside boot root: {key}")
        if not dest.is_file():
            groups[volume, mount].add(relative)
    missing = []
    for (volume, mount), paths in groups.items():
        absent = extract(args, volume, root / mount, sorted(paths))
        # launchd also uses unprefixed paths for overlaid Cryptex services.
        if volume == "OS":
            for overlay in ("Cryptex1,SystemOS", "Cryptex1,AppOS"):
                if absent:
                    absent = extract(args, overlay, root, absent)
        missing.extend((root / mount / p) for p in absent)
    for key, program in jobs:
        if root / program[1:] in missing:
            print(f"Absent from firmware: {key} -> {program}")
            continue
        with (root / program[1:]).open("rb") as stream:
            if stream.read(4) not in (b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe",
                                       b"\xca\xfe\xba\xbf"):
                raise ValueError(f"Expected Mach-O executable for {key}: {program}")
    print(f"Checked {len(jobs)} entries, {len(set(p for _, p in jobs))} executable paths")
    if missing:
        raise SystemExit(f"{len(missing)} executables absent from firmware")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ipsw", type=Path)
    parser.add_argument("root", type=Path)
    parser.add_argument("--extractor", type=Path, required=True)
    parser.add_argument("--device", required=True)
    populate(parser.parse_args())
