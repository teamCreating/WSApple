"""Check WSApple's iOS data volumes with the iNT Foundation and sysroot probes."""

import argparse
import hashlib
import json
from pathlib import Path
import plistlib
import shutil
import subprocess
import tempfile


def invoke(command, cwd, expected=None):
    result = subprocess.run(command, cwd=cwd, capture_output=True, timeout=180)
    if result.returncode or (expected is not None and result.stdout != expected):
        raise RuntimeError(
            f"{command!r} in {cwd} returned {result.returncode}, expected stdout {expected!r}, "
            f"got {result.stdout[-1024:]!r}, stderr {result.stderr[-2048:]!r}"
        )


def check(args, root):
    workspace = root / "workspace"
    other = root / "another working directory"
    other.mkdir()
    dyld = args.sysroot / "usr/lib/dyld"
    original = hashlib.sha256(dyld.read_bytes()).hexdigest()
    invoke([args.tool, "prepare", "--source", args.sysroot, "--out", workspace], root)
    inventory = json.loads((workspace / "workspace.json").read_text(encoding="utf-8"))
    firmware = inventory["firmware"]
    if firmware["platform"] != "ios" or not Path(inventory["default_data"]).is_dir():
        raise RuntimeError("missing iOS default data volume")

    # NSBundle reads the domain name from the application's own Info.plist.
    identifier = "org.wsapple.defaults"
    bundle = root / "Defaults.app"
    bundle.mkdir()
    probe = bundle / "Defaults"
    shutil.copyfile(args.defaults, probe)
    info = dict(CFBundleIdentifier=identifier, CFBundleExecutable=probe.name, CFBundleVersion="1")
    (bundle / "Info.plist").write_bytes(plistlib.dumps(info, fmt=plistlib.FMT_BINARY))
    run = [args.tool, "run", "--workspace", workspace, "--app", identifier, "--host", args.host]
    environments = {
        "default": [],
        "isolated": ["--isolated", "work"],
        "temporary": ["--temporary"],
    }

    def defaults(cwd, environment, *arguments):
        invoke([*run, *environments[environment], "--", probe, *arguments], cwd, b"defaults ok\n")

    # The guest's set command synchronizes and independently rereads its plist.
    # The temporary copy must disappear before the next invocation.
    markers = {"default": "A", "isolated": "B", "temporary": "C"}
    for environment, marker in markers.items():
        defaults(root, environment, "expect")
        defaults(root, environment, "set", marker)

    reopened = {**markers, "temporary": None}
    for environment, marker in reopened.items():
        defaults(other, environment, "expect", *([] if marker is None else [marker]))

    # sysroot.c checks open("/usr/lib/dyld", O_WRONLY) returns EROFS.
    invoke([*run, "--", args.sysroot_probe], other, b"dyld_v1")
    if hashlib.sha256(dyld.read_bytes()).hexdigest() != original:
        raise RuntimeError(f"the system loader changed during the test: {dyld}")

    homes = {}
    for path in workspace.rglob(f"{identifier}.plist"):
        values = plistlib.loads(path.read_bytes()).values()
        found = [name for name, marker in markers.items() if marker in values]
        if len(found) != 1 or found[0] in homes:
            raise RuntimeError(f"unexpected preference domain at {path}")
        homes[found[0]] = str(path.parents[2].relative_to(workspace))
    if set(homes) != {"default", "isolated"}:
        raise RuntimeError(f"unexpected persistent homes: {homes}")
    if any((workspace / "environments/temporary").iterdir()):
        raise RuntimeError("temporary session was not removed")
    report = {
        "app": identifier,
        "version": firmware["version"],
        "build": firmware["build"],
        "cache_count": len(firmware["caches"]),
        "main_uuid": firmware["caches"][0]["uuid"],
        "homes": homes,
        "written": markers,
        "reopened": reopened,
        "dyld_sha256": original,
        "write_denied": True,
    }
    print(json.dumps(report, indent=2))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("tool", "sysroot", "host", "defaults", "sysroot-probe"):
        parser.add_argument(f"--{name}", type=lambda p: Path(p).resolve(strict=True), required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="wsapple-ios-") as directory:
        check(args, Path(directory))


if __name__ == "__main__":
    main()
