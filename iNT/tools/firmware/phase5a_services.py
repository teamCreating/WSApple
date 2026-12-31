"""Populate a private copy of a Phase 5A boot root from its matching IPSW."""
import argparse
import os
from collections import defaultdict
from pathlib import Path, PurePosixPath
import plistlib
import subprocess
import tempfile


DATABASE = "System/Library/xpc/launchd.plist"
VERSION = "System/Library/CoreServices/SystemVersion.plist"
ZONEINFO = "/usr/share/zoneinfo.default"
DRIVERS = "System/Library/DriverExtensions"
# Health and Reminders also ship wildcard web credentials that cannot be
# represented on Windows. Extract their top-level files via phase5a.paths
# and enumerate only their portable subtrees here.
STOCK_TREES = tuple(f"private/var/staged_system_apps/{name}.app" for name in (
    "AppleTV", "Books", "Calculator", "Camera", "Compass", "Contacts",
    "FaceTime", "Fitness", "Games", "Home", "Journal", "Magnifier",
    "Maps", "MobileCal", "MobileMail", "MobileSMS", "MobileStore", "MobileTimer",
    "Music", "News", "Passbook", "Passwords", "Podcasts", "Preview",
    "Stocks", "Tips", "VoiceMemos", "Weather",
)) + tuple(f"private/var/staged_system_apps/{name}.app/{folder}"
           for name in ("Health", "Reminders")
           for folder in ("_CodeSignature", "PlugIns", "Metadata.appintents"))

SERVICE_TREES = tuple(f"System/Library/{name}" for name in (
    "Accounts", "AppRemovalServices", "Audio/Plug-Ins", "BackBoard", "BulletinDistributor", "CacheDelete", "CoreDuet", "CoreServices",
    "DefaultsConfigurations", "DeviceConfiguration", "DuetActivityScheduler", "DuetExpertCenter",
    "DuetKnowledgeBase", "EventTimingProfiles", "FeatureFlags", "HIDPlugins", "KerberosPlugins",
    "Frameworks/MediaToolbox.framework/D27", "Frameworks/MediaToolbox.framework/Default",
    # PaperKit in Notes resolves paint_kernel from the PencilKit bundle.
    "Frameworks/PencilKit.framework",
    "PrivateFrameworks/MediaExperience.framework/D27",
    # Preferences resolves nested bundles by path when a pane is opened.
    # The shared cache contains their code but not the bundle resources.
    "PrivateFrameworks/Settings",
    # TextInput bundles describe layouts. The on-device dictionaries,
    # syllables and nested language models live on the OS volume separately.
    "LinguisticData/RequiredAssets_en.bundle", "LinguisticData/en",
    "LinguisticData/RequiredAssets_zh.bundle", "LinguisticData/RequiredAssets_zh-Hans.bundle",
    "LifecyclePolicy", "LocationBundles", "MediaStreamPlugins", "PairedSyncServices", "PerfPowerTelemetry",
    "PowerExceptions", "PreferencesSyncBundles", "RunningBoard", "Sandbox/Profiles", "SpringBoardPlugins",
    "StreamingExtractorPlugins", "SyncBundles", "SystemConfiguration", "SystemStatus",
    "Trial/AllowedFactorsAndDefaults", "Trial/Defaults", "Trial/NamespaceDescriptors",
    "UserEventPlugins", "UserManagement", "UserNotifications", "replicatord",
    "WRM", "WirelessInsights/TrialAssets",
)) + tuple(f"System/Library/PrivateFrameworks/{name}.framework" for name in (
    # Notes persists the device-specific local account name from AccountsUI.
    "AccountsUI",
    "BatteryAlgorithms", "BatteryCenter", "BatteryDischarge", "BatteryIntelligence", "BatteryKit",
    # MobilePhone's CallsAppServices loads PeopleSuggester configuration,
    # vocabulary and bundled prediction models together.
    "KRExperiments", "LowPowerMode", "OSIntelligence", "PeopleSuggester",
    "PerfPowerMetricMonitor", "PerfPowerServicesMetadata",
    "PerfPowerServicesReader", "PowerExperience", "PowerUI", "PowerLog", "PowerlogAccounting",
    "PowerlogControl", "PowerlogCore", "PowerlogDatabaseReader", "PowerlogFullOperators",
    "PowerlogHelperdOperators", "PowerlogLiteOperators",
    # PhotosFormats initializes Tungsten from its bundled default.metallib.
    "Tungsten",
)) + (
    # Model I/O discovers USD plug-ins, shaders and MaterialX libraries on OS.
    # Keep the sibling dylib links out of the regular-file inventory.
    "usr/lib/usd/usd", "usr/lib/usd/libraries",
)


def stock_files(listing):
    files = set(service_tree_files(listing, STOCK_TREES))
    # A partially populated bundle would make first-boot staging fail after
    # the launcher has already published the system root.
    for tree in STOCK_TREES:
        if tree.endswith(".app"):
            for name in (PurePosixPath(tree).stem, "Info.plist", "Assets.car", "_CodeSignature/CodeResources"):
                if f"/{tree}/{name}" not in files:
                    raise ValueError(f"Incomplete system application: {tree}/{name}")
    return files


def driver_plists(names):
    seen = set()
    for name in names:
        if not name.endswith(".dext") or len(name) == 5 or "/" in name or name.casefold() in seen:
            raise ValueError(f"Unexpected driver bundle: {name!r}")
        seen.add(name.casefold())
        path = f"/{DRIVERS}/{name}/Info.plist"
        location(path)
        yield path


def os_listing(args, directory, *options, volume='OS'):
    directories = [directory] if isinstance(directory, str) else directory
    listing = subprocess.run([str(args.extractor.resolve()), "-device", args.device, "-volume",
                              volume, *options, str(args.ipsw), *directories], capture_output=True, text=True,
                             encoding="utf-8", check=True)
    return listing.stdout.splitlines()


def service_tree_files(paths, roots=SERVICE_TREES):
    prefixes = tuple(root + "/" for root in roots)
    seen = set()
    for relative in paths:
        path = "/" + relative
        location(path)
        if not relative.startswith(prefixes) or relative.casefold() in seen:
            raise ValueError(f"Unexpected service resource: {relative!r}")
        seen.add(relative.casefold())
        yield path


def driver_jobs(args):
    plists = list(driver_plists(os_listing(args, DRIVERS)))
    if not plists:
        raise ValueError("Empty driver extension inventory")
    with tempfile.TemporaryDirectory() as tmp:
        extract(args, "OS", tmp, [name[1:] for name in plists], required=True)
        for name in plists:
            info = plistlib.loads((Path(tmp) / name[1:]).read_bytes())
            yield name, driver_executable(name, info)


def driver_resources(args):
    yield f"/{DRIVERS}/com.apple.DriverKit-AppleBCMWLAN.dext/AppleBCMWLANV3Signposts.plist"
    yield "/System/Cryptexes/OS/System/DriverKit/System/Library/dyld/dyld_shared_cache_arm64e"
    for group in ("Frameworks", "PrivateFrameworks"):
        base = f"System/DriverKit/System/Library/{group}"
        for name in os_listing(args, base):
            if not name.endswith(".framework") or "/" in name:
                raise ValueError(f"Unexpected DriverKit framework: {name!r}")
            yield from resources(f"/{base}/{name}/Info.plist")


def framework_metadata(base, names):
    # Cached images still need their bundle identity for CFBundle and
    # weak framework lookup, even when they do not host an XPC service.
    seen = set()
    for name in names:
        if not name.endswith(".framework"):
            continue
        if name == ".framework" or "/" in name or name.casefold() in seen:
            raise ValueError(f"Unexpected framework bundle: {name!r}")
        seen.add(name.casefold())
        bundle = f"/{base}/{name}"
        location(f"{bundle}/Info.plist")
        # On D27AP 24C69 the IOKit image is in the shared cache. Its
        # CFBundle metadata and signature live in the version directory.
        if bundle == "/System/Library/Frameworks/IOKit.framework":
            yield f"{bundle}/Versions/A/Resources/Info.plist"
            yield f"{bundle}/Versions/A/_CodeSignature/CodeResources"
        else:
            yield from resources(f"{bundle}/Info.plist")


def framework_models(base, paths):
    for relative in paths:
        path = f"/{base}/{relative}"
        location(path)
        parts = relative.split("/")
        if not (parts[0].endswith(".framework") and parts[0] != ".framework" and (
                (len(parts) == 2 and (parts[1].endswith((".mom", ".omo", ".cdm")) or
                 (parts[1].startswith("default_factors_") and parts[1].endswith("_fbs.bin") and
                  len(parts[1]) > len("default_factors__fbs.bin")))) or
                (len(parts) == 3 and parts[1].endswith(".momd") and parts[1] != ".momd"))):
            raise ValueError(f"Unexpected framework model: {relative!r}")
        yield path


def driver_executable(name, info):
    executable = info.get("CFBundleExecutable")
    if not isinstance(executable, str) or not executable or "/" in executable:
        raise ValueError(f"Invalid driver executable in {name}")
    program = name.rsplit("/", 1)[0] + "/" + executable
    location(program)
    return program


def service_directories():
    yield "System/Library/DarwinDirectory/system/users"
    yield "System/Library/DarwinDirectory/system/groups"
    yield "System/Library/PerfPowerTelemetry/MetadataReports"
    yield "System/Library/PPM/BatteryModels/D27"
    private = "System/Library/PrivateFrameworks"
    for name in ("AppProtection", "CoreDuet", "CoreDuetContext", "NetworkRelay"):
        yield f"{private}/{name}.framework"
        yield f"{private}/{name}.framework/_CodeSignature"
    yield f"{private}/CoreDuet.framework/Policies"


def service_resources(args):
    # Inventory regular files on the matching OS volume. Framework
    # directories may already exist with only Info.plist or a daemon.
    with tempfile.TemporaryDirectory() as tmp:
        extract(args, "OS", tmp, list(service_directories()), required=True)
        return {"/" + p.relative_to(tmp).as_posix() for p in Path(tmp).rglob("*") if p.is_file()}


def timezone_directories():
    # -paths copies the regular files immediately inside each directory.
    yield ZONEINFO
    for region in ("Africa", "America", "America/Argentina", "America/Indiana", "America/Kentucky",
                   "America/North_Dakota", "Antarctica", "Arctic", "Asia", "Atlantic", "Australia",
                   "Brazil", "Canada", "Chile", "Etc", "Europe", "Indian", "Mexico", "Pacific", "US"):
        yield f"{ZONEINFO}/{region}"


def early_helpers(build, device):
    # Direct launchd spawns observed on D27AP, outside the job tables.
    # /bin/sh and HorizonSetup are not present on these restore volumes.
    if build == "24C69" and device.lower() == "d27ap":
        yield "/System/Library/PrivateFrameworks/MobileAccessoryUpdater.framework/Support/auearlyboot"
        for name in ("aidearlyboot", "finish_demo_restore", "FinishRestoreFromBackup",
                     "init_exclavekit", "init_featureflags", "MobileAssetEarlyBootTask",
                     "MSUEarlyBootTask", "prng_seedctl", "sysstatuscheck", "tzinit"):
            yield "/usr/libexec/" + name


def programs(database, labels=(), *, extensions_only=False, daemons_only=False):
    if extensions_only:
        if labels or daemons_only:
            raise ValueError("Extension selection cannot include launch daemons")
        yield from extension_programs(database)
        return
    requested = set(labels)
    if requested:
        available = {job.get("Label") for job in database["LaunchDaemons"].values()}
        unknown = requested - available
        if unknown:
            raise ValueError(f"Unknown LaunchDaemon labels: {sorted(unknown)}")
    for key, job in database["LaunchDaemons"].items():
        if requested and job.get("Label") not in requested:
            continue
        argv = job.get("ProgramArguments")
        yield key, job.get("Program") or (argv[0] if argv else None)
    if requested or daemons_only:
        return
    yield from extension_programs(database)
    # Framework-hosted XPC services have no LaunchDaemons entry. Keep
    # each registration even when several frameworks share an executable.
    for owner, state in database.get("SystemLibraryTreeState", {}).items():
        for index, bundle in enumerate(state["_serviceBundles"]):
            yield f"{owner}._serviceBundles[{index}]", bundle["_executablePath"]


def extension_programs(database):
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


def resources(program):
    """Include enclosing bundles, e.g. a daemon under Framework/Support."""
    for parent in PurePosixPath(program).parents:
        if parent.suffix in (".app", ".appex", ".framework", ".xpc", ".bundle", ".fs", ".dext"):
            for name in ("Info.plist", "_CodeSignature/CodeResources"):
                yield str(parent / name)


SAFARI_TREES = (
    "System/Library/Frameworks/SafariServices.framework",
    "System/Library/Frameworks/WebKit.framework",
    *(f"System/Library/PrivateFrameworks/{name}.framework" for name in (
        "MobileSafari", "MobileSafariUI", "SafariSharedUI", "SafariCore",
        "SafariShared", "WebBookmarks", "SafariFoundation")),
)


def safari_resources(args):
    # UIKit reads AutoFill mappings from OS even before Safari starts.
    for filename in ("ABAutoCompleteMappings.plist", "Localizable.loctable", "Assets.car"):
        yield f"/System/Library/PrivateFrameworks/AutoFillUI.framework/{filename}"
    # Discover localized tables, toolbar presets and WebKit scripts on the
    # overlay. Keep guest paths unprefixed so OS files retain precedence.
    listing = os_listing(args, SAFARI_TREES, "-list-files", volume="Cryptex1,SystemOS")
    yield from service_tree_files(listing, SAFARI_TREES)


def supporting_files(paths):
    metadata = {path for program in paths for path in resources(program)}
    # Standalone dependencies found outside the D27AP 24C69 shared cache.
    # Keep Cryptex files under their actual mounts for dyld's fallback lookup.
    if "/usr/libexec/lockdownd" in paths:
        metadata.add("/System/Cryptexes/OS/usr/lib/libramrod.dylib")
    frameworks = "/System/Library/PrivateFrameworks"
    # On a fresh volume HMDHAPMetadata constructs its initial database
    # from this framework resource, which is outside the dyld cache.
    homekit = f"{frameworks}/HomeKitDaemon.framework"
    if f"{homekit}/Support/homed" in paths:
        metadata.add(f"{homekit}/plain-metadata.config")
    extensions = "/System/Library/ExtensionKit/Extensions"
    for program, name, mount in (
        (f"{frameworks}/DeviceRecovery.framework/Support/devicerecoveryd",
         "DeviceRecoveryBrainSupport", "/System/Cryptexes/OS"),
        (f"{frameworks}/SiriTTSTraining.framework/SiriTTSTrainingAgent", "SiriTTSTraining", ""),
        (f"{extensions}/KonaSynthesizer.appex/KonaSynthesizer", "TextToSpeechKonaSupport", ""),
        (f"{extensions}/GenerativePartnerPrototypeExtension.appex/GenerativePartnerPrototypeExtension",
         "iWorkImport", ""),
    ):
        if program in paths:
            binary = f"{mount}{frameworks}/{name}.framework/{name}"
            metadata.add(binary)
            metadata.update(resources(binary))
    return metadata


def launch_plists(database, jobs):
    # The packed database also names LaunchAngels, NanoLaunchDaemons
    # and developer-mode plists outside System/Library/LaunchDaemons.
    return {key for key, _ in jobs if key in database["LaunchDaemons"]
            and key.startswith("/System/Library/") and key.endswith(".plist")}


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
        extracted = len(batch) - len(absent)
        if os.environ.get("WSUAP_INSTALL_PROGRESS") == "1":
            print(f"WSUAP_PROGRESS ImageServices {extracted} 0", flush=True)
        else:
            print(f"{volume}: extracted {extracted} files", flush=True)
        paths = paths[len(batch):]
    return missing


def missing_files(root, paths):
    """Group absent files by firmware volume, including gaps in an existing tree."""
    groups = defaultdict(set)
    for path in sorted(paths):
        volume, mount, relative = location(path)
        dest = root / mount / relative
        if not dest.resolve().is_relative_to(root):
            raise ValueError(f"Path outside boot root: {path}")
        if not dest.is_file():
            groups[volume, mount].add(relative)
    return groups


def unexpected_gaps(missing, build, device, allow_known=False):
    if allow_known and build == "24C69" and device.lower() == "d27ap":
        # These launchd registrations have no executable on any of the
        # three restore volumes. Keep reporting them in the inventory.
        return missing - {
            "/usr/appleinternal/libexec/ptdremoted", "/usr/local/libexec/harbord",
            "/usr/sbin/dietapplecamerad", "/usr/sbin/sntpd",
            "/Applications/Siri AI.app/Siri AI", "/usr/local/libexec/carrierutilitiesd",
            "/usr/local/bin/cellularcertd",
            "/System/Library/PrivateFrameworks/RealityCamera.framework/realitycamerad",
        }
    return missing


def vision_resources(args, base, frameworks):
    # The shared cache supplies code, but not the detector graph, weights
    # or language resources. Only request frameworks present on this volume.
    vision = tuple(f"{base}/{name}" for name in frameworks if name in {
        "TextRecognition.framework", "Vision.framework", "VisionCore.framework",
        "VisionKit.framework", "VisionKitCore.framework"})
    if vision:
        yield from service_tree_files(os_listing(args, vision, "-list-files"), vision)


def populate(args):
    root = args.root.resolve(strict=True)
    with tempfile.TemporaryDirectory() as tmp:
        extract(args, "OS", tmp, [DATABASE, VERSION], required=True)
        for name in (DATABASE, VERSION):
            if (Path(tmp) / name).read_bytes() != (root / name).read_bytes():
                raise ValueError(f"Firmware mismatch: {name}")
    if getattr(args, "vision_only", False):
        resources = set()
        for base in ("System/Library/Frameworks", "System/Library/PrivateFrameworks"):
            resources.update(vision_resources(args, base, os_listing(args, base)))
        for (volume, mount), pending in missing_files(root, resources).items():
            extract(args, volume, root / mount, sorted(pending), required=True)
        print(f"Vision resources available: {len(resources)}")
        return
    database = plistlib.loads((root / DATABASE).read_bytes())
    jobs = list(programs(database, args.launch_daemon, extensions_only=args.extensions_only,
                         daemons_only=args.daemons_only))
    full = not (args.launch_daemon or args.extensions_only or args.daemons_only)
    if full:
        build = plistlib.loads((root / VERSION).read_bytes())["ProductBuildVersion"]
        jobs.extend(("early boot", path) for path in early_helpers(build, args.device))
        if build == "24C69" and args.device.lower() == "d27ap":
            drivers = list(driver_jobs(args))
            print(f"Driver extensions: {len(drivers)}")
            jobs.extend(drivers)
    paths = {program for _, program in jobs}
    metadata = supporting_files(paths) | launch_plists(database, jobs)
    if full and build == "24C69" and args.device.lower() == "d27ap":
        system_cache = root / "SystemTrustCache"
        if not system_cache.resolve().is_relative_to(root):
            raise ValueError("SystemTrustCache outside boot root")
        if not system_cache.exists():
            subprocess.run([str(args.extractor.resolve()), "-device", args.device, "-volume",
                            "Cryptex1,SystemOS", "-static-trust-cache", "-out",
                            str(system_cache), str(args.ipsw)], check=True)
        for group in ("Frameworks", "PrivateFrameworks"):
            base = f"System/Library/{group}"
            frameworks = os_listing(args, base)
            metadata.update(framework_metadata(base, frameworks))
            metadata.update(vision_resources(args, base, frameworks))
            models = set(framework_models(base, os_listing(args, base, "-framework-models")))
            print(f"{group} model resources: {len(models)}")
            metadata.update(models)
        metadata.update(driver_resources(args))
        metadata.update(safari_resources(args))
        stock = stock_files(os_listing(args, STOCK_TREES, "-list-files"))
        for (_, mount), pending in missing_files(root, stock).items():
            extract(args, "OS", root / mount, sorted(pending), required=True)
        print(f"System application files: {len(stock)}")
        # The framework also contains volume tables for other device families.
        # Include its shared policies and only the D27 subtree on d27ap.
        media = "System/Library/PrivateFrameworks/MediaExperience.framework"
        for entry in os_listing(args, media):
            if entry.endswith(".plist") and "/" not in entry:
                location(f"/{media}/{entry}")
                metadata.add(f"/{media}/{entry}")
        plugins = set(service_tree_files(os_listing(args, SERVICE_TREES, "-list-files")))
        print(f"Service configuration and plug-in resources: {len(plugins)}")
        # CoreServices includes both launch targets and their data. Count
        # registered binaries only in the executable inventory.
        metadata.update(plugins - paths)
        metadata.update(service_resources(args))
        metadata.update(("/System/Library/DarwinDirectory/configuration.plist",
                         "/System/Library/DarwinDirectory/system/recordStore.data",
                         "/private/var/db/DarwinDirectory/local/recordStore.data",
                         "/System/Library/LinguisticData/Info.plist",
                         "/System/Library/LinguisticData/MecabraDictionaryRapidUpdates_Info.plist",
                         "/System/Library/ThermalMonitor/D27AP-Info.plist"))
        metadata.update(("/usr/share/icu/icutzformat.txt", "/usr/share/icu/icudt78l.dat",
                         "/System/Library/xpc/extensions.plist", "/System/Library/xpc/extensions.plist.sig",
                         "/System/Library/xpc/foreground_user_endpoints.plist", "/usr/libexec/ThermalModelParameters.plist"))
        pending = []
        for directory in timezone_directories():
            dest = root / directory[1:]
            if not dest.resolve().is_relative_to(root):
                raise ValueError(f"Path outside boot root: {directory}")
            if not dest.is_dir():
                pending.append(directory[1:])
        extract(args, "OS", root, pending, required=True)
        metadata.update((f"{ZONEINFO}/+VERSION", f"{ZONEINFO}/America/Los_Angeles"))
    missing = set()
    for (volume, mount), pending in missing_files(root, paths | metadata).items():
        absent = extract(args, volume, root / mount, sorted(pending))
        # launchd also uses unprefixed paths for overlaid Cryptex services.
        if volume == "OS":
            for overlay in ("Cryptex1,SystemOS", "Cryptex1,AppOS"):
                if absent:
                    absent = extract(args, overlay, root, absent)
        missing.update("/" + (PurePosixPath(mount) / p).as_posix() for p in absent)
    print(f"Supporting files available: {len(metadata - missing)}/{len(metadata)}")
    for path in sorted(metadata & missing):
        print(f"Missing supporting file: {path}")
    missing.intersection_update(paths)
    for key, program in jobs:
        if program in missing:
            print(f"Absent from firmware: {key} -> {program}")
            continue
        with (root / program[1:]).open("rb") as stream:
            if stream.read(4) not in (b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe",
                                       b"\xca\xfe\xba\xbf"):
                raise ValueError(f"Expected Mach-O executable for {key}: {program}")
    print(f"Checked {len(jobs)} entries, {len(paths)} executable paths")
    if full:
        missing = unexpected_gaps(missing, build, args.device, getattr(args, "allow_known_24c69_gaps", False))
    if missing:
        raise SystemExit(f"{len(missing)} executables absent from firmware")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ipsw", type=Path)
    parser.add_argument("root", type=Path)
    parser.add_argument("--extractor", type=Path, required=True)
    parser.add_argument("--device", required=True)
    parser.add_argument("--allow-known-24c69-gaps", action="store_true",
                        help="allow only known absent D27AP 24C69 binaries for launcher installations")
    subset = parser.add_mutually_exclusive_group()
    subset.add_argument("--vision-only", action="store_true",
                        help="add missing Vision and text recognition resources to an existing matching system root")
    subset.add_argument("--daemons-only", action="store_true",
                        help="populate every LaunchDaemon without installing additional app extensions")
    subset.add_argument("--extensions-only", action="store_true",
                        help="populate AppExtensions and AppRemovalServices without adding daemons")
    subset.add_argument("--launch-daemon", action="append", default=[], metavar="LABEL",
                        help="only populate matching LaunchDaemons and their supporting files (repeatable)")
    populate(parser.parse_args())
