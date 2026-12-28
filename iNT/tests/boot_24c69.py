"""Replay the local 2ba20eb RTX 3050 build. Close the window after contrast capture."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

from boot_regression import check


BUILD = Path(__file__).resolve().parents[2] / "build"
RUNTIME = BUILD / "regression-2ba20eb-capture"
ROOT = BUILD / "phase5a-home4-root-24C69"
ROOT_HASH = "d0d7b4cd8d33a742ff517d0f8f840349200e7f6dc8c0d90279e1ce8e407354b8"
BATTERY_SERVICES = ("com.apple.powerd", "com.apple.batteryintelligenced")
BASELINES = {
    "battery": (
        BUILD / "regression-24C69-battery06", BUILD / "regression-24C69-background",
        "7af444cc68fb1bf118ef230ffb4d51c25ec0b1e21fafefe39fcd991cc722357f",
        "564aee0d14d31fb7e3dd971778cdc99df90a73203f6e244d2b72998e3da4bb29",
        BATTERY_SERVICES,
    ),
}
FILES = {
    "iuwp.exe": "35c6fae8a136514608bdf06216e0d9ebab798f4e43471aa8d91be110d768191e",
    "iuwp_phase3.dll": "50a36297cbfde87de5b899cc0b42755eb2e26c077f3cb32df1100e1b2e87415a",
    "phase3-sessiond.exe": "e66a21de26317378465e26f632a5f400a29941a82ca39d7701d2daeab009aada",
    "wsm_reims.dll": "36aac1b43dc1574ac92988e80d024d5513a45b550511a794f4a51e070fbe60e8",
    "Runtime/System/iUWPGPU.bundle/Info.plist": "5abda96f63bc2ac93f3a8a4ab739b069f4365301f0d48d96413d006fbb2fa99c",
    "Runtime/System/iUWPGPU.bundle/iUWPGPU": "817fcf437398f3cdcac3492cba7cac44ed89afa6cc4093d93cbd73620d7b527d",
}
# Service identity mappings used by the expanded process table build.
SERVICE_IPC = {
    "iuwp_phase3.dll": "913a967968b4b9a547cb097cbcfa46d65cea00caf1ecf8f13f0ce9e7e0985f67",
    "phase3-sessiond.exe": "d63cda3d9577b734892fa246a65842b00e2b1b5d9a450e623a65de3ba6a4ec46",
}
POLICY_IPC = {
    "iuwp_phase3.dll": "d718d31a69f02655dc050db28b1355fee3c7dbf4007c8c89d88948b21246b71f",
    "phase3-sessiond.exe": "7a9f8b2b13c746d0ea277d1d3b4752be92bc466f662519cc447a64ed3d218eb8",
}
IPC_WAKE_FIX = {
    "iuwp_phase3.dll": "f87a1ee27233f6ee8bbc9e115098d22eed9d1e1dafdf6bf1cd22bf94812da001",
    "phase3-sessiond.exe": "b422d66f90079751be34e1f99b7d2058bdc3d2dc93205d5f773fa4565bbe89f7",
}
BOOT_ATTACH_FIX = {
    "iuwp_phase3.dll": "5eb560a7e14e35c1bcb1f9f91e084bbac95bff6d8aae864bc9aa1ca9429cb9e0",
    "phase3-sessiond.exe": "146143cfd27e0ff6d30425a83135e9c195fffcf0144349257c756fe01994704c",
}
SLIM_BRIDGE_FIX = {
    "iuwp_phase3.dll": "849979e555b7c83de4d1bd67dff0149ceec1eb363a8c286b3e3acbc56c516922",
    "phase3-sessiond.exe": "ee8b17c37092a8e063af2ff1daa1381329e597f95cec414e011cab7210220ac2",
}
SERVE_PRIO_FIX = {
    "iuwp_phase3.dll": "751e55a84ec95dc88c770935fd913b7a86b58f2124ab54f3ab48d26cb85fc135",
    "phase3-sessiond.exe": "c34973f9555ea6d41365408ae6a16dc21c6a14bf7bca6f20952291e0c26fbbd1",
}
SYMPTOMSD_IPC = {
    "iuwp_phase3.dll": "e962df950244fe5b5a3c78f1fa73e6c99db3d4105d10025c3c54987fbaab1e8d",
    "phase3-sessiond.exe": "275fc90f6163ab2db4a3e4b40ae92418882da26f03b9522bc5600184035af4ad",
}
SENDER_HINT_IPC = {
    "iuwp_phase3.dll": "f19ff8b0ed4080d803e3f583b0a04bfb5e30151e15c675127a1ad56a93b72844",
    "phase3-sessiond.exe": "bfde0034bc6043eef5960582a30b66da83664edec7e3e615f8b0c8fe32eaec07",
}
TRANSFER_IPC = {
    "iuwp_phase3.dll": "b33f5f772a48f756532fc31de1c32cc400026b7f79a3c461a157cf32c1ad57be",
    "phase3-sessiond.exe": "d2cae07f8567a14e95823d8219d61de8698c646393468d655a42134a3eaa1c70",
}
SEND_WATCH_IPC = {
    "iuwp_phase3.dll": "99238e3a311bfd3b8a72d0ade5d2e3dc8dae728e671c6a94c0b04c7fde676bdc",
    "phase3-sessiond.exe": "b7f4d7f5777fb845578f75793a896bf1c6f539ec6c1a20f211e62f872a13e2d2",
}
ROUTED_IPC = {
    "iuwp_phase3.dll": "6484a98d2af6c6b7dcecd856962fd903fe637b32275262d12f2aa1da4d2453b7",
    "phase3-sessiond.exe": "8fd8fa2b1481af57a538d3952d1caa8c96efaa4eaab25f13ea76bec12fb89bd1",
}
STAGING_IPC = {
    "iuwp_phase3.dll": "46dd056e448a08bb3a51c42fc56e73019b7b08875cc095e6dd0d08e08d88667a",
    "phase3-sessiond.exe": "5fdc653297280bf1aabb7157350b09e9de6148d61c7644c9a7c17d4d8205e475",
}
HANDOFF_IPC = {
    "iuwp_phase3.dll": "6c04450abd2c2a18f1882ca378e95653858a3e2ed4aa29f25a2bf55c20c36194",
    "phase3-sessiond.exe": "86113acf72da6e97a77c623c63adad716a73995b7711b5e159b4d4db64c00a19",
}
SHORT_SCAN_IPC = {
    "iuwp_phase3.dll": "1abb700e2953579af92c8f65b8280ffbd08dcb313391954201a07bb3b5acc0fd",
    "phase3-sessiond.exe": "7d957716bcd244b6f9e1989209def6d373ff98d9128a2da479624ce64876b09b",
}
INDEXED_IPC = {
    "iuwp_phase3.dll": "ea155b34e84e5fe287a424a8f8a59df1ae9e8ab1f5f1b886ddd71770cffbe305",
    "phase3-sessiond.exe": "995ed39f2dbc9f1005d7cf940869faf47d560046a974c5ae2302d68a4185fbd8",
}
DATA_FILE_IPC = {
    "iuwp_phase3.dll": "5f126137192d89a0ec1d4425574928b553b2af921fe396ead47cf16d11967d53",
    "phase3-sessiond.exe": "aa74b4ac1e5b916491c0eeebcb946319b14fcca71aad234e97c0abc6b67f6987",
}
TEMP_FILE_IPC = {
    "iuwp_phase3.dll": "4638ce887431c526dc0b5cac348269bb528b41a2470041ca9eb15c4472ba7332",
    "phase3-sessiond.exe": "fc4a6ebe6cbb5691cb4e69dc1c4f11c79ce0b056a278c28056465dbb9e4d4e03",
}
SEND_POSSIBLE_IPC = {
    "iuwp_phase3.dll": "822546409bc4075e05d27524975f8b2a75f1ac04b03fe4d5a2f76fbb8f751205",
    "phase3-sessiond.exe": "1a9a36630cc8372e9f9acbdefa0ee983b85c5bcec3c9cc23b81d350f5bc019ea",
}


def service_options(expanded, process_limit=None):
    if expanded:
        return ["--boot-process-limit", str(process_limit or 128), "--track-installed-daemons"]
    return ["--boot-process-limit", "64", "--track-installed-daemons", "--disable-missing-jobs"]


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").digest()


def root_hash(root):
    result = hashlib.sha256()
    for name in sorted(f.relative_to(root).as_posix() for f in root.rglob("*") if f.is_file()):
        result.update(name.encode() + b"\0" + digest(root / name))
    return result.hexdigest()


def record(folder, identity, candidate, collector_exit, *, tested_host=None, required=()):
    try:
        result = check(folder)
    except (KeyError, OSError, ValueError) as error:
        result = dict(withinBudget=False, error=str(error))
    result.update(rootHash=identity, candidate=candidate, collectorExit=collector_exit)
    if required:
        # A missing window paint must not erase independently confirmed
        # daemon launches. Unknown evidence is distinct from no matching exec.
        try:
            report = json.loads((folder / "phase5a.json").read_text(encoding="utf-8"))
            services = report["services"]
        except (KeyError, OSError, ValueError):
            result["requiredImages"] = dict.fromkeys(required, None)
        else:
            result["requiredImages"] = {
                name: services.get(name, {}).get("imageVerified") is True for name in required
            }
            result["requiredCrashes"] = [
                dict(label=name, pid=attempt["pid"], **attempt["crashSignal"])
                for name in dict.fromkeys(required)
                for attempt in services.get(name, {}).get("attempts", ())
                if attempt.get("imageVerified") and "crashSignal" in attempt
            ]
    if tested_host:
        result["testedHostSha256"] = tested_host
        if result.get("hostSha256", tested_host) != tested_host:
            result.update(withinBudget=False, error="Host changed between preflight and capture")
    output = json.dumps(result, indent=2)
    (folder / "regression.json").write_text(output + "\n", encoding="utf-8")
    print(output)
    # The collector also checks unrelated service targets. Preserve its status separately.
    return int(not result["withinBudget"] or result["runtimeExitCode"] != 0 or
               bool(result.get("requiredCrashes")) or not all(result.get("requiredImages", {}).values()))


def expanded_reports(folder, reference, sysroot=None):
    """Analyze completed traces outside the timed run and its acceptance checks."""
    import boot_ipc_waits
    import boot_timing
    import springboard_progress
    for name, analyze, inputs in (
        ("ipc-waits.json", boot_ipc_waits.analyze, (folder, reference if reference.is_dir() else None, sysroot)),
        ("springboard-progress.json", springboard_progress.analyze, (reference, folder)),
        ("boot-timing.json", boot_timing.analyze, (folder,)),
    ):
        try:
            report = analyze(*inputs)
            with (folder / name).open("x", encoding="utf-8") as stream:
                json.dump(report, stream, indent=2)
                stream.write("\n")
        except (KeyError, OSError, ValueError, TypeError) as error:
            print(f"{name} unavailable: {error}", file=sys.stderr)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("evidence", type=Path, help="new evidence directory")
    parser.add_argument("--baseline", choices=BASELINES,
                        help="replay a pinned service root, runtime and required daemon set")
    parser.add_argument("--candidate", type=Path, help="separate root with additional services")
    parser.add_argument("--require-daemon", action="append", default=[], metavar="LABEL",
                        help="require the collector to verify this daemon's target image (repeatable)")
    parser.add_argument("--candidate-runtime", type=Path,
                        help="test a rebuilt host in a separate directory with pinned GPU and IPC files")
    parser.add_argument("--expanded-services", action="store_true",
                        help="test expanded IPC and the firmware job policy without overrides")
    parser.add_argument("--expanded-process-limit", type=int, choices=range(128, 225), metavar="128..224",
                        help="process budget for expanded services, including launchd (default 128)")
    parser.add_argument("--policy-fileports", action="store_true",
                        help="use the pinned bridge with live guest NECP policy sessions")
    parser.add_argument("--send-possible", action="store_true",
                        help="pin the policy bridge with remote listener send readiness")
    parser.add_argument("--temp-fileports", action="store_true",
                        help="pin the send-possible bridge with live anonymous data files")
    parser.add_argument("--data-fileports", action="store_true",
                        help="pin the temporary file bridge with live read-only data files")
    parser.add_argument("--indexed-notifications", action="store_true",
                        help="pin the data file bridge with indexed no-senders subscriptions")
    parser.add_argument("--short-scans", action="store_true",
                        help="pin the indexed bridge with early completion of rights scans")
    parser.add_argument("--handoff-wake", action="store_true",
                        help="wake on queued receive-right handoff and trace display request routing")
    parser.add_argument("--compact-staging", action="store_true",
                        help="use handoff wakeups with CPU-free IPC staging buffers")
    parser.add_argument("--rpc-routes", action="store_true",
                        help="trace direct send-once reply serials in the compact staging bridge")
    parser.add_argument("--send-watch", action="store_true",
                        help="arm sender wakes on full queues and isolate WSM route diagnostics")
    parser.add_argument("--ipc-wake-fix", action="store_true",
                        help="use the symptomsd bridge rebuilt with core/ipc wakeup fixes")
    parser.add_argument("--boot-attach-fix", action="store_true",
                        help="use the ipc-wake-fix bridge with single-RTT BootAttach and no timer sweep on reads")
    parser.add_argument("--slim-bridge-fix", action="store_true",
                        help="use the boot-attach-fix bridge built without desktop vgpu/display static imports")
    parser.add_argument("--serve-prio-fix", action="store_true",
                        help="use the slim bridge with ABOVE_NORMAL serve_child IPC server threads")
    parser.add_argument("--symptomsd-role", action="store_true",
                        help="use the sender-hints bridge with the firmware symptomsd account")
    parser.add_argument("--sender-hints", action="store_true",
                        help="revalidate cached Mach sender locations and trace transfer routes")
    parser.add_argument("--transfer-routes", action="store_true",
                        help="trace the outer receiver of in-transit Mach rights")
    parser.add_argument("--fresh-data-dir", type=Path, help="separate new volume for expanded cold boots")
    args = parser.parse_args()
    if args.fresh_data_dir and not args.expanded_services:
        parser.error("--fresh-data-dir requires --expanded-services")
    if args.expanded_process_limit is not None and not args.expanded_services:
        parser.error("--expanded-process-limit requires --expanded-services")
    variants = (args.short_scans, args.handoff_wake, args.compact_staging, args.rpc_routes, args.send_watch,
                args.transfer_routes, args.sender_hints, args.symptomsd_role, args.ipc_wake_fix,
                args.boot_attach_fix, args.slim_bridge_fix, args.serve_prio_fix)
    if any(variants):
        if (not args.expanded_services or sum(variants) != 1 or args.indexed_notifications
                or args.policy_fileports or args.send_possible or args.temp_fileports or args.data_fileports):
            parser.error("Select one expanded bridge with --expanded-services")
    if args.indexed_notifications and (not args.expanded_services or args.policy_fileports or
                                       args.send_possible or args.temp_fileports or args.data_fileports):
        parser.error("--indexed-notifications requires expanded services and selects its own bridge")
    if (args.policy_fileports or args.send_possible or args.temp_fileports or args.data_fileports) and not args.expanded_services:
        parser.error("Fileports and send readiness require the expanded service runtime")
    if args.baseline and (args.candidate or args.candidate_runtime or args.expanded_services):
        parser.error("A pinned baseline cannot take candidate overrides")
    if args.expanded_services and not (args.candidate_runtime and args.candidate):
        parser.error("Expanded services require a separate runtime and candidate firmware")
    runtime = args.candidate_runtime.resolve() if args.candidate_runtime else RUNTIME
    root = args.candidate.resolve() if args.candidate else ROOT
    expected_root, expected_host = ROOT_HASH, FILES["iuwp.exe"]
    if args.baseline:
        root, runtime, expected_root, expected_host, required = BASELINES[args.baseline]
        args.require_daemon.extend(required)
    if args.candidate_runtime and runtime == RUNTIME:
        parser.error("Use a separate candidate runtime")
    host = runtime / "iuwp.exe"
    tested_host = digest(host).hex()
    if not args.candidate_runtime and tested_host != expected_host:
        parser.error("Baseline host changed")
    ipc = POLICY_IPC if args.policy_fileports else SERVICE_IPC
    if args.send_possible:
        ipc = SEND_POSSIBLE_IPC
    if args.temp_fileports:
        ipc = TEMP_FILE_IPC
    if args.data_fileports:
        ipc = DATA_FILE_IPC
    if args.indexed_notifications:
        ipc = INDEXED_IPC
    if args.short_scans:
        ipc = SHORT_SCAN_IPC
    if args.handoff_wake:
        ipc = HANDOFF_IPC
    if args.compact_staging:
        ipc = STAGING_IPC
    if args.rpc_routes:
        ipc = ROUTED_IPC
    if args.send_watch:
        ipc = SEND_WATCH_IPC
    if args.transfer_routes:
        ipc = TRANSFER_IPC
    if args.sender_hints:
        ipc = SENDER_HINT_IPC
    if args.symptomsd_role:
        ipc = SYMPTOMSD_IPC
    if args.ipc_wake_fix:
        ipc = IPC_WAKE_FIX
    if args.boot_attach_fix:
        ipc = BOOT_ATTACH_FIX
    if args.slim_bridge_fix:
        ipc = SLIM_BRIDGE_FIX
    if args.serve_prio_fix:
        ipc = SERVE_PRIO_FIX
    files = FILES | ipc if args.expanded_services else FILES
    for name, expected in files.items():
        if name == "iuwp.exe":
            continue
        if digest(runtime / name).hex() != expected:
            parser.error(f"Runtime changed: {name}")
    identity = root_hash(root)
    if not args.candidate and identity != expected_root:
        parser.error("Baseline firmware changed")
    env = os.environ.copy()
    env.pop("IUWP_BOOT_ROUTE_ID", None)
    env.pop("IUWP_BOOT_ROUTE_FILE", None)
    trace_routes = (args.send_watch or args.transfer_routes or args.sender_hints
                    or args.symptomsd_role or args.ipc_wake_fix or args.boot_attach_fix
                    or args.slim_bridge_fix or args.serve_prio_fix)
    if trace_routes:
        env["IUWP_BOOT_ROUTE_FILE"] = str(args.evidence.resolve() / "boot-routes.log")
    if args.handoff_wake or args.compact_staging or args.rpc_routes or trace_routes:
        env["IUWP_BOOT_ROUTE_ID"] = "5b9175"
    env.pop("IUWP_GPU_TRACE", None)
    env.update(WSM_REIMS_DLL=str(runtime / "wsm_reims.dll"), IUWP_BOOT_CAPTURE_CONTRAST="1",
               IUWP_GPU_CAPTURE_MIN_RGB="192")
    command = [sys.executable, Path(__file__).with_name("phase5a.py"), root, "--host", host,
               "--evidence-dir", args.evidence, "--window", "--capture-window-frame", "--display", "390x844@3",
               "--boot-clock-divisor", "4", "--instruction-limit", "600000000000",
               "--timeout-ms", "240000", "--prepare-log-dirs", "--prepare-user-dirs", "--prepare-bgra8",
               *service_options(args.expanded_services, args.expanded_process_limit)]
    if args.fresh_data_dir:
        command.extend(["--fresh-data-dir", args.fresh_data_dir])
    if args.evidence.exists():
        parser.error("Use a fresh evidence directory")
    run = subprocess.run(command, env=env)
    if not args.evidence.is_dir():
        parser.error("Collector failed before creating evidence")
    status = record(args.evidence, identity, bool(args.candidate or args.candidate_runtime),
                    run.returncode, tested_host=tested_host, required=args.require_daemon)
    if args.expanded_services and (args.evidence / "workers").is_dir():
        expanded_reports(args.evidence, BUILD / "phase5a-battery-06", root)
    return status


if __name__ == "__main__":
    sys.exit(main())
