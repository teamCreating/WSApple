"""Check iOS network options through real Windows shortcuts using the local TapLamp fixture."""

import argparse
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from ios_windows import ROOT, SHELL, Shortcut, isolated_desktop, launcher


def check_network(app, expected):
    # Inspect the native window owner after the shell, WSApple and Python
    # launchers have all processed their arguments. TapLamp makes no requests.
    command = subprocess.check_output([
        shutil.which("pwsh"), "-NoProfile", "-NonInteractive", "-Command",
        f"(Get-Process -Id {app.process.pid} -ErrorAction Stop).CommandLine",
    ], timeout=15)
    modes = re.findall(rb'(?:^|\s)--network\s+(\S+)', command)
    if modes != [expected.encode()]:
        raise AssertionError(f"expected one --network {expected} on PID {app.process.pid}, got {modes}")
    print(f"PID {app.process.pid} network {expected}", flush=True)


def exercise(options):
    identifier = "org.ioswine.fixture.taplamp"
    with tempfile.TemporaryDirectory(prefix="WSApple network ") as temp, isolated_desktop() as desktop:
        workspace = Path(temp) / "workspace"
        subprocess.run([options.tool, "prepare", "--source", options.sysroot, "--out", workspace],
                       check=True, stdout=subprocess.DEVNULL)
        if launcher.install(workspace / "Apps", options.taplamp, expected_id=identifier):
            raise RuntimeError("TapLamp installation failed")

        invalid = workspace / "invalid.lnk"
        for command in ([*SHELL, invalid, "-Workspace", workspace, "-App", identifier,
                         "-Tool", options.tool, "-Network", "invalid"],
                        [options.tool, "window", "--workspace", workspace, "--app", identifier,
                         "--describe", "--network", "invalid"]):
            result = subprocess.run(command, capture_output=True, timeout=30)
            if not result.returncode or invalid.exists() or b"network" not in result.stderr.lower():
                raise AssertionError(f"unexpected invalid network handling: {result}")

        def shortcut(name, *flags):
            return Shortcut(options, workspace, desktop, name, identifier, *flags)

        default = shortcut("default")
        client = shortcut("client", "-Network", "Client")
        with default.open() as app:
            check_network(app, "off")
            client.restore(app)
            check_network(app, "off")
        with client.open() as app:
            check_network(app, "client")
            default.restore(app)
            check_network(app, "client")
        for mode in ("loopback", "off"):
            with shortcut(mode, "-Network", mode).open() as app:
                check_network(app, mode)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sysroot", type=Path, required=True)
    parser.add_argument("--tool", type=Path, default=ROOT / "wsm/target/release/wsapple.exe")
    parser.add_argument("--host", type=Path, default=ROOT / "iNT/build/iuwp.exe")
    parser.add_argument("--taplamp", type=Path, default=ROOT / "iNT/build/TapLamp.ipa")
    exercise(parser.parse_args())
