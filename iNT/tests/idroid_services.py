# SPDX-License-Identifier: GPL-3.0-or-later
"""iPhone job policy from tiann/iDroid tools/fwprep/{launchd,data}.go.

Compile a host service plan independently of the firmware's signed cache.
Service overrides and first-boot preferences belong on the guest data volume.
"""
from copy import deepcopy
from hashlib import file_digest
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import stat
import tempfile
import uuid

SOURCE = Path(__file__).resolve().parents[1] / "third_party/idroid"
RULES = json.loads((SOURCE / "ios-launchd.json").read_text(encoding="utf-8"))
DISABLED = frozenset((SOURCE / "ios-disabled.txt").read_text(encoding="ascii").splitlines())
PRESERVE = frozenset(RULES["core"] + RULES["eager"])
SENTINEL = "usr/libexec/AuthenticationServicesAgent"
# Wire format shared with src/darwin/service_policy.hpp.
REMOVE, SPECULATIVE, SEMAPHORE, EVENT = 1, 2, 4, 8
# Per-definition deletions, independent of the fallback spawn reasons.
REGISTRY_KEYS = {"RunAtLoad": 2, "KeepAlive": 4, "LaunchEvents": 8, "_LimitLoadToDeviceTree": 16}
SEYMOUR = 32
BOOT_MODE = "iUWP/ios-boot-mode"
DATA_DIRS = (
    "tmp", "vm", "boot", "containers/Shared/SystemGroup", "containers/Data/System",
    "containers/Bundle/Application", "mobile/Library/Preferences", "mobile/Library/Caches",
    "mobile/Media", "root/Library/Preferences", "root/Library/Caches", "db/timezone",
    "run/lockdown", "logs/CrashReporter", "installd/Library/Caches", "keybags",
)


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


def volume_path(data, relative):
    path = data / relative
    resolved, base = path.resolve(), data.resolve()
    if resolved != base / relative or not resolved.is_relative_to(base):
        raise ValueError(f"unexpected redirected data path: {relative}")
    return path


def volume_mode(data):
    """Old iDroid volumes have no record of the original Setup selection."""
    path = volume_path(data, BOOT_MODE)
    if not os.path.lexists(path):
        return None
    if path.is_file() and path.stat().st_size <= 32:
        mode = path.read_text(encoding="ascii").strip()
        if mode in ("manual", "skip-setup", "diagnostic-home"):
            return mode
    raise ValueError("invalid iDroid boot mode marker")


def merge_preferences(data, relative, values, *, defaults=None, create_only=False, remove=(), retire_true=(),
                      fmt=plistlib.FMT_BINARY):
    """Update only owned settings on an isolated, locked iDroid data volume."""
    path = volume_path(data, relative)
    prefs = {}
    if os.path.lexists(path):
        if not path.is_file() or path.stat().st_size > 4 << 20:
            raise ValueError(f"invalid preferences: {relative}")
        if create_only:
            return False
        content = path.read_bytes()
        prefs = plistlib.loads(content)
        if not isinstance(prefs, dict):
            raise ValueError(f"preferences must be a dictionary: {relative}")
        fmt = plistlib.FMT_BINARY if content.startswith(b"bplist00") else plistlib.FMT_XML
    updated = {**(defaults or {}), **prefs}
    for key in remove:
        updated.pop(key, None)
    for key in retire_true:
        if updated.get(key) is True:
            del updated[key]
    updated.update(values)
    if updated == prefs and all(type(prefs[key]) is type(value) for key, value in values.items()):
        return False
    payload = plistlib.dumps(updated, fmt=fmt, sort_keys=False)
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=path.parent) as folder:
        temporary = Path(folder) / path.name
        temporary.write_bytes(payload)
        temporary.replace(path)
    return True


# Only the three removable apps in the 24C69 acceptance set. Never stage a
# placeholder, a poster proxy or an arbitrary directory from the data volume.
STAGED_APPS = {
    "MobileNotes": ("com.apple.mobilenotes", "b48234338907f335387c9b93a84fca148786c798a3a226b5be746a8eafc69fac"),
    "MobileSafari": ("com.apple.mobilesafari", "5cfd41a390116be58c9399a2192bf2be70fcee60f1d29a2b8664ec153a41d3d5"),
    "Photos": ("com.apple.mobileslideshow", "44b29bf923398b4fa5fcc87d9f45b4880b67d99476880034f742ce47653b5341"),
}


def stage_system_apps(root, data):
    """fwprep stageIntoBundleContainer on a new volume, keeping the IPSW read-only."""
    staged = volume_path(root, "private/var/staged_system_apps")
    if not staged.is_dir():
        return []
    bundles = volume_path(data, "containers/Bundle/Application")
    if any(bundles.iterdir()):
        raise ValueError("system app staging requires an empty bundle directory")
    installed = []
    with tempfile.TemporaryDirectory(dir=data) as temp:
        for name, (identifier, digest) in STAGED_APPS.items():
            app = staged / (name + ".app")
            if not os.path.lexists(app):
                continue
            # Check the whole tree before following any Info.plist or copying
            # resources. The archive extractor emits no links or device files.
            pending = [app]
            while pending:
                entry = pending.pop()
                s = entry.lstat()
                if (getattr(s, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT or
                        not (stat.S_ISDIR(s.st_mode) or (stat.S_ISREG(s.st_mode) and s.st_nlink == 1))):
                    raise ValueError(f"invalid staged entry: {entry}")
                if stat.S_ISDIR(s.st_mode):
                    pending.extend(entry.iterdir())
            info = plistlib.loads((app / "Info.plist").read_bytes())
            with (app / name).open("rb") as stream:
                actual = file_digest(stream, "sha256").hexdigest()
            if (not isinstance(info, dict) or info.get("CFBundleIdentifier") != identifier or
                    info.get("CFBundleExecutable") != name or actual != digest or
                    not (app / "_CodeSignature/CodeResources").is_file() or not (app / "Assets.car").is_file()):
                raise ValueError(f"unexpected 24C69 staged app: {name}")
            key = str(uuid.uuid4()).upper()
            container = Path(temp) / key
            container.mkdir()
            meta = {
                "MCMMetadataActiveDPClass": -1, "MCMMetadataContentClass": 1,
                "MCMMetadataCreator": "com.apple.mobile.installd", "MCMMetadataIdentifier": identifier,
                "MCMMetadataInfo": {"com.apple.MobileInstallation.ContentProtectionClass": -1},
                "MCMMetadataOwnership": {"gid": 33, "mode": "u+rwx,g+rx,o+rx", "uid": 33, "version": 1},
                "MCMMetadataSchemaVersion": 1, "MCMMetadataUUID": key, "MCMMetadataVersion": 11,
            }
            (container / ".com.apple.mobile_container_manager.metadata.plist").write_bytes(
                plistlib.dumps(meta, fmt=plistlib.FMT_BINARY))
            shutil.copytree(app, container / app.name, copy_function=shutil.copyfile)
            installed.append(identifier)
        for container in Path(temp).iterdir():
            container.rename(bundles / container.name)
    return installed


def seed_display_preferences(data):
    """Keep explicit global choices. This virtual device has no Medina display pipe."""
    changed = merge_preferences(data, "Managed Preferences/mobile/.GlobalPreferences.plist", {},
                                defaults={"CAEnableDeepFramebuffer": False,
                                          "com.apple.arkit.planeEstimation.mlOnANEDevices": False})
    animation = merge_preferences(data, "Managed Preferences/mobile/com.apple.coreanimation.plist",
                                  {"CAEnableMedina": False})
    # The host can store RGhA but cannot attach those surfaces to Metal.
    # Ask IconServices to use its standard asset renderer. Never replace a
    # guest's existing feature choices or import diagnostic content flags.
    icons = merge_preferences(data, "preferences/FeatureFlags/Domain/IconServices.plist", {},
                              defaults={"EnhancedGlass": {"Enabled": False}})
    return changed or animation or icons


def seed_data_volume(data):
    """fwprep's directory skeleton and initial persona. Keep any guest-created users."""
    for relative in DATA_DIRS:
        volume_path(data, relative).mkdir(parents=True, exist_ok=True)
    return merge_preferences(data, "keybags/persona.kb", {
        "UsePersonaManifestVersion": 1, "UsePersonaGenerationID": 1, "UserPersonaDictionary": {},
    }, create_only=True)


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
    changes = []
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
            changes.append((key, label, REMOVE))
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
            mask = sum(bit for name, bit in REGISTRY_KEYS.items() if name in job and name not in entry)
            if entry.get("MachServices") != job.get("MachServices"):
                mask |= SEYMOUR
            if mask:
                changes.append((key, label, mask))
        buckets[bucket].append(label)
        # An ambiguous label must satisfy every matching definition.
        records[label] = records.get(label, flags) & flags
    for label in DISABLED - PRESERVE:
        records[label] = REMOVE
    for values in buckets.values():
        values.sort()
    # A partial projection must never displace the legacy fallback.
    supported = bool(changes) and all(
        len(key) <= 511 and re.fullmatch(r"/System/Library/[A-Za-z0-9]+/[A-Za-z0-9+._-]+\.plist", key)
        and (not mask & (16 | SEYMOUR) or key == f"/System/Library/LaunchDaemons/{label}.plist")
        and not (mask & 15 & ~records[label]) for key, label, mask in changes)
    with (folder / "idroid-services.tsv").open("x", encoding="utf-8", newline="\n") as stream:
        stream.write("iNT-iPhone-2\n" if supported else "iNT-iPhone-1\n")
        for label, flags in sorted(records.items()):
            paths = programs.get(label, set())
            path = next(iter(paths)) if len(paths) == 1 else ""
            if not path.startswith("/") or any(c in path for c in "\r\n\t\0"):
                path = ""
            stream.write(f"{flags}\t{label}\t{path}\n")
        if supported:
            stream.write(f"@registration\t{len(changes)}\n")
            for key, label, mask in sorted(changes):
                stream.write(f"{mask}\t{label}\t{key}\n")
    summary = dict(revision=RULES["revision"], appCryptex=cryptex, originalEntries=len(jobs),
                   retainedEntries=len(kept), disabledLabels=len(DISABLED),
                   registrationPlan=dict(encoded=supported, definitions=len(changes),
                                         removed=sum(mask == REMOVE for _, _, mask in changes),
                                         deletions=sum(mask.bit_count() for _, _, mask in changes),
                                         deviceTree=sum(bool(mask & 16) for _, _, mask in changes),
                                         seymour=sum(bool(mask & SEYMOUR) for _, _, mask in changes)),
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
    from phase5a import configure_services, lock_system_data, prepare_idroid_data, prepare_initial_directories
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
        mode = volume_mode(data) if reuse else "skip-setup"
        if not reuse:
            prepare_initial_directories(root, data, logs=True, users=True)
        configure_services(root, data, "idroid", reuse, sync_overrides=True)
        prepare_idroid_data(root, data, mode or "skip-setup", reuse)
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
