# SPDX-License-Identifier: GPL-3.0-or-later
"""iPhone job policy from tiann/iDroid tools/fwprep/{launchd,data}.go.

Compile a host service plan independently of the firmware's signed cache.
Service overrides and first-boot preferences belong on the guest data volume.
"""
from copy import deepcopy
import json
import os
from pathlib import Path
import plistlib
import re
import tempfile

SOURCE = Path(__file__).resolve().parents[1] / "third_party/idroid"
RULES = json.loads((SOURCE / "ios-launchd.json").read_text(encoding="utf-8"))
DISABLED = frozenset((SOURCE / "ios-disabled.txt").read_text(encoding="ascii").splitlines())
PRESERVE = frozenset(RULES["core"] + RULES["eager"])
SENTINEL = "usr/libexec/AuthenticationServicesAgent"
# Wire format shared with src/darwin/service_policy.hpp.
REMOVE, SPECULATIVE, SEMAPHORE, EVENT = 1, 2, 4, 8


def program(job):
    value = job.get("Program")
    if isinstance(value, str) and value:
        return value
    args = job.get("ProgramArguments")
    return args[0] if isinstance(args, list) and args and isinstance(args[0], str) else ""


def prune_jobs(jobs, app_cryptex):
    """pruneSystemJobs for iPhone. Keep every unrelated key and Mach endpoint."""
    result = {}
    for key, job in jobs.items():
        if not isinstance(job, dict):
            result[key] = job
            continue
        label = job.get("Label", "")
        if label in PRESERVE:
            result[key] = job
            continue
        if label in DISABLED or (not app_cryptex and program(job).startswith("/System/Cryptexes/App/")):
            continue
        entry = deepcopy(job)
        if label not in RULES["startup"]:
            entry.pop("RunAtLoad", None)
        entry.pop("KeepAlive", None)
        if label not in RULES["keepEvents"]:
            entry.pop("LaunchEvents", None)
        if label == "com.apple.spaceattributiond":
            entry.pop("_LimitLoadToDeviceTree", None)
        if label == "com.apple.fitcore" and isinstance(entry.get("MachServices"), dict):
            entry["MachServices"].pop("com.apple.aps.seymour", None)
        result[key] = entry
    return result


def disabled_database(previous):
    """iDroid disableSystemDaemons, iPhone defaults with no optional packages."""
    result = dict(previous)
    for label in RULES["reenable"]:
        result.pop(label, None)
    result.update(dict.fromkeys(DISABLED, True))
    return result


def merge_preferences(data, relative, values, *, defaults=None, create_only=False):
    """Update only owned settings on an isolated, locked iDroid data volume."""
    path = data / relative
    if not path.resolve().is_relative_to(data.resolve()):
        raise ValueError(f"preferences outside the data volume: {relative}")
    prefs = {}
    fmt = plistlib.FMT_BINARY
    if os.path.lexists(path):
        if not path.is_file() or path.stat().st_size > 4 << 20:
            raise ValueError(f"invalid preferences: {relative}")
        if create_only:
            return False
        content = path.read_bytes()
        prefs = plistlib.loads(content)
        if not isinstance(prefs, dict):
            raise ValueError(f"preferences must be a dictionary: {relative}")
        if not content.startswith(b"bplist00"):
            fmt = plistlib.FMT_XML
    updated = {**(defaults or {}), **prefs, **values}
    if updated == prefs and all(type(prefs[key]) is type(value) for key, value in values.items()):
        return False
    payload = plistlib.dumps(updated, fmt=fmt, sort_keys=False)
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=path.parent) as folder:
        temporary = Path(folder) / path.name
        temporary.write_bytes(payload)
        temporary.replace(path)
    return True


def seed_display_preferences(data):
    """iDroid seedManagedGlobalPrefs. The system display accepts 8-bit BGRA."""
    return merge_preferences(data, "Managed Preferences/mobile/.GlobalPreferences.plist", {},
                             defaults={"CAEnableDeepFramebuffer": False})


def compile_plan(root, folder):
    with (root / "System/Library/xpc/launchd.plist").open("rb") as stream:
        jobs = plistlib.load(stream)["LaunchDaemons"]
    # WSApple also extracts the App cryptex at its mounted guest path.
    cryptex = any((root / prefix / SENTINEL).is_file() for prefix in
                  ("private/preboot/Cryptexes/App", "System/Cryptexes/App"))
    kept = prune_jobs(jobs, cryptex)
    buckets = {k: [] for k in ("core", "eager", "startup", "onDemand", "disabled", "missingCryptex")}
    records = {}
    programs = {}
    for key, job in jobs.items():
        if not isinstance(job, dict):
            continue
        label = job.get("Label")
        if not isinstance(label, str) or not label:
            continue
        if not re.fullmatch(r"[a-zA-Z0-9_.+-]{1,255}", label):
            raise ValueError(f"invalid service label in {key}")
        path = program(job)
        programs.setdefault(label, set()).add(path)
        flags = 0
        if key not in kept:
            bucket = "disabled" if label in DISABLED else "missingCryptex"
            flags = REMOVE
        elif label in PRESERVE:
            bucket = "core" if label in RULES["core"] else "eager"
        else:
            bucket = "startup" if label in RULES["startup"] else "onDemand"
            entry = kept[key]
            if not entry.get("RunAtLoad") and ("RunAtLoad" in job or "KeepAlive" in job):
                flags |= SPECULATIVE
            if "KeepAlive" in job:
                flags |= SEMAPHORE
            if "LaunchEvents" in job and "LaunchEvents" not in entry:
                flags |= EVENT
        buckets[bucket].append(label)
        # An ambiguous label must satisfy every matching definition.
        records[label] = records.get(label, flags) & flags
    for label in DISABLED - PRESERVE:
        records[label] = REMOVE
    for values in buckets.values():
        values.sort()
    with (folder / "idroid-services.tsv").open("x", encoding="utf-8", newline="\n") as stream:
        stream.write("iNT-iPhone-1\n")
        for label, flags in sorted(records.items()):
            paths = programs.get(label, set())
            path = next(iter(paths)) if len(paths) == 1 else ""
            if not path.startswith("/") or any(c in path for c in "\r\n\t\0"):
                path = ""
            stream.write(f"{flags}\t{label}\t{path}\n")
    summary = dict(revision=RULES["revision"], appCryptex=cryptex, originalEntries=len(jobs),
                   retainedEntries=len(kept), disabledLabels=len(DISABLED),
                   matchedDisabledLabels=len(set(buckets["disabled"])),
                   absentDisabledLabels=sorted(DISABLED - programs.keys()),
                   absentPreservedLabels=sorted(PRESERVE - programs.keys()),
                   counts={k: len(v) for k, v in buckets.items()})
    with (folder / "idroid-services.json").open("x", encoding="utf-8") as stream:
        json.dump(dict(summary, groups=buckets, disabledLabelsAll=sorted(DISABLED),
                       retainedEvents=RULES["keepEvents"], clearOldOverrides=RULES["reenable"]),
                  stream, indent=2, ensure_ascii=False)
    # A host-side inspection artifact only. Never install as an Apple cache.
    with (folder / "idroid-jobs.plist").open("xb") as stream:
        plistlib.dump(kept, stream, fmt=plistlib.FMT_BINARY, sort_keys=False)
    return summary


def prepare_session(root, data, policy):
    """Prepare the direct launcher without keeping a Python supervisor alive."""
    from phase5a import configure_services, lock_system_data, seed_idroid_home
    root, data, policy = root.resolve(), data.resolve(), policy.absolute()
    if data.is_relative_to(root) or root.is_relative_to(data):
        raise ValueError("iDroid data must be separate from the firmware")
    if policy.resolve().is_relative_to(root) or policy.resolve().is_relative_to(data):
        raise ValueError("host policy must be outside the firmware and data volume")
    if os.path.lexists(policy) or not policy.parent.is_dir():
        raise ValueError("host policy requires a new file in an existing directory")
    with tempfile.TemporaryDirectory() as work, lock_system_data(data):
        summary = compile_plan(root, Path(work))
        if not summary["matchedDisabledLabels"]:
            raise ValueError("firmware has no matching iPhone services")
        data.mkdir(parents=True, exist_ok=True)
        reuse = any(data.iterdir())
        configure_services(root, data, "idroid", reuse)
        seed_idroid_home(root, data)
        seed_display_preferences(data)
        if reuse:
            # Like fwprep job, remove obsolete overrides on the marked iDroid
            # volume only. The separate Phase 5A reuse-data probe stays read-only.
            db = data / "db/com.apple.xpc.launchd/disabled.plist"
            old = plistlib.loads(db.read_bytes())
            updated = disabled_database(old)
            if updated != old:
                with tempfile.NamedTemporaryFile(dir=db.parent, delete=False) as staged:
                    temporary = Path(staged.name)
                    staged.write(plistlib.dumps(updated, fmt=plistlib.FMT_XML))
                try:
                    temporary.replace(db)
                finally:
                    temporary.unlink(missing_ok=True)
            migrated = db.with_name("disabled.migrated")
            if not os.path.lexists(migrated):
                migrated.touch(exist_ok=False)
        with policy.open("xb") as stream:
            stream.write((Path(work) / "idroid-services.tsv").read_bytes())


if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description="Inspect iDroid's iPhone job plan without booting iOS")
    parser.add_argument("root", type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--output", type=Path, help="new directory outside the firmware")
    mode.add_argument("--prepare-session", type=Path, metavar="DATA", help="prepare an isolated iDroid data volume")
    parser.add_argument("--policy-file", type=Path, help="new host policy file for --prepare-session")
    options = parser.parse_args()
    root = options.root.resolve()
    if not (root / "System/Library/xpc/launchd.plist").is_file():
        parser.error("missing System/Library/xpc/launchd.plist")
    if bool(options.prepare_session) != bool(options.policy_file):
        parser.error("--prepare-session and --policy-file must be used together")
    if options.prepare_session:
        try:
            prepare_session(root, options.prepare_session, options.policy_file)
        except (OSError, ValueError, RuntimeError, plistlib.InvalidFileException) as exc:
            parser.error(str(exc))
        raise SystemExit(0)
    output = options.output.resolve()
    if output.is_relative_to(root) or output.exists():
        parser.error("output must be new and outside the firmware")
    output.mkdir(parents=True)
    print(json.dumps(compile_plan(root, output), indent=2))
