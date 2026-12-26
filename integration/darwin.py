"""Run a single, firmware-free ARM64 Mach-O through the iNT and WSM CLIs."""

import argparse
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import tempfile


MESSAGE = b"Darwin ARM64\n"
EXIT_STATUS = 37  # Distinguish the guest's exit from a launcher returning success.


def executable():
    """One RX __TEXT segment and LC_MAIN. No SDK, linker or dyld required."""
    svc = 0xD4001001  # svc #0x80
    code = struct.pack(
        "<18I",
        0xD2800000,                         # mov x0, #0 (a no-op trap must fail)
        0x92800370,                         # mov x16, #-28 (task_self_trap)
        svc,
        0x34000180,                         # cbz w0, fail (MACH_PORT_NULL)
        0x3100041F,                         # cmn w0, #1
        0x54000140,                         # b.eq fail (MACH_PORT_DEAD)
        0xD2800020,                         # mov x0, #1 (stdout)
        0x10000161,                         # adr x1, message (PC + 44)
        0xD2800002 | (len(MESSAGE) << 5),   # mov x2, #length
        0xD2800090,                         # mov x16, #4 (write)
        svc,
        0xF100001F | (len(MESSAGE) << 10),  # cmp x0, #length
        0x54000061,                         # b.ne fail
        0xD2800000 | (EXIT_STATUS << 5),    # mov x0, #status
        0x14000002,                         # b exit
        0xD2800C60,                         # fail: mov x0, #99
        0xD2800030,                         # exit: mov x16, #1
        svc,
    ) + MESSAGE
    header = struct.pack("<8I", 0xFEEDFACF, 0x0100000C, 0, 2, 2, 72 + 24, 0, 0)
    entry = len(header) + 72 + 24
    text = struct.pack("<II16s4Q4I", 0x19, 72, b"__TEXT", 0x100000000, 16384,
                       0, entry + len(code), 5, 5, 0, 0)
    main = struct.pack("<IIQQ", 0x80000028, 24, entry, 0)
    return header + text + main + code


def clean_environment():
    return {k: v for k, v in os.environ.items()
            if not k.upper().startswith(("WSM_", "IUWP_", "DYLD_"))}


def matches(platform, reject, code, stdout, stderr):
    if not reject:
        return code == EXIT_STATUS and stdout == MESSAGE and not stderr
    # A launcher failure mentioning the host architecture is not a loader rejection.
    if platform == "ios":
        return code == 125 and not stdout and b"expected a thin ARM64 MH_EXECUTE" in stderr
    return code == 1 and not stdout and b"expected ARM64 Mach-O, got CPU type 0x1000007" in stderr


def check(platform, route, command, runtime, env, name, payload):
    row = dict(platform=platform, route=route, image=name,
               sha256=hashlib.sha256(payload).hexdigest(), passed=False)
    try:
        result = subprocess.run(command, cwd=runtime, env=env, stdin=subprocess.DEVNULL,
                                capture_output=True, timeout=30)
    except (OSError, subprocess.TimeoutExpired) as error:
        return dict(row, error=str(error))
    row.update(exit=result.returncode, stdout=result.stdout.decode(errors="replace"),
               stderr=result.stderr.decode(errors="replace"),
               passed=matches(platform, name == "foreign", result.returncode,
                              result.stdout, result.stderr))
    return row


def run_matrix(iuwp, wsm, launcher=None):
    env = clean_environment()
    with tempfile.TemporaryDirectory(prefix="darwin-") as folder:
        runtime = Path(folder)
        (runtime / "cache").mkdir()
        binaries = runtime / "rootfs" / "bin"
        binaries.mkdir(parents=True)
        home = runtime / "home"
        home.mkdir()
        image = executable()
        # Keep the payload identical, but mark the second image as x86_64.
        foreign = image[:4] + struct.pack("<I", 0x01000007) + image[8:]
        for name, payload in (("probe", image), ("foreign", foreign)):
            path = binaries / name
            path.write_bytes(payload)
            for platform, host, args in (
                ("ios", iuwp, ["--home", home, "--bundle-id", "com.example.Probe", path]),
                ("macos", wsm, ["run", "--runtime", runtime, "--", f"/bin/{name}"]),
            ):
                yield check(platform, "direct", [host.resolve(), *args], runtime, env, name, payload)
                if launcher:
                    # The launcher must remove inherited private session state.
                    inherited = dict(env, WSM_SESSION="invalid-test-session", WSM_PHASE5="1", IUWP_SUPERVISED="1")
                    command = ["pwsh", "-NoProfile", "-File", launcher.resolve(), platform, *args]
                    yield check(platform, "launcher", command, runtime, inherited, name, payload)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iuwp", type=Path)
    parser.add_argument("wsm", type=Path)
    parser.add_argument("--launcher", type=Path, help="also check routing through the workspace launcher")
    args = parser.parse_args()
    for host in (args.iuwp, args.wsm):
        if not host.is_file():
            parser.error(f"missing host {host}")
    failures = [row for row in run_matrix(args.iuwp, args.wsm, args.launcher) if not row["passed"]]
    if failures:
        raise SystemExit("\n".join(map(str, failures)))
    print(f"iNT and WSM passed ARM64 task_self, write, exit({EXIT_STATUS}) and x86_64 rejection")


if __name__ == "__main__":
    main()
