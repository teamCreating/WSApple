"""Exercise a real ARM64 request and reply through the single-IPA launcher on Windows x64."""
import argparse
from pathlib import Path
import plistlib
import re
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
ZIG = ROOT / ".venv/Lib/site-packages/ziglang/zig.exe"


def build(directory, server):
    # Reuse the interop fixture including out-of-line memory, reply rights and a port set.
    target = "server" if server else "client"
    source = directory / (target + ".c")
    source.write_text(f"""
#define ECHO_SERVICE "org.test.echo"
#define main echo_main
#include "echo.c"
#undef main
int main(void) {{
    char *args[] = {{"probe", "{target}", 0}};
    int result = echo_main(2, args);
    return result == {77 if server else 78} ? 0 : result;
}}
""", encoding="ascii")
    obj = target + ".o"
    subprocess.run([ZIG, "cc", "-target", "aarch64-ios", "-c", "-O2", "-ffreestanding", "-mno-red-zone",
                    "-fno-stack-protector", f"-I{ROOT}/tests/guest", f"-I{ROOT}/tools/wsm/phase3", source,
                    "-o", obj], cwd=directory, check=True)
    subprocess.run([ZIG, "build-exe", obj, "-target", "aarch64-ios", f"-L{ZIG.parent}/lib/libc/darwin",
                    "-fentry=_main", "-fno-compiler-rt", f"-femit-bin={target}"], cwd=directory, check=True)
    return directory / target


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--sysroot", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as temp:
        directory = Path(temp)
        client, worker = build(directory, False), build(directory, True)
        package = directory / "Probe.ipa"
        bundle = "Payload/Probe.app/"
        with zipfile.ZipFile(package, "w") as archive:
            archive.write(client, bundle + "client")
            archive.writestr(bundle + "Info.plist", plistlib.dumps(dict(
                CFBundleIdentifier="org.test.client", CFBundleExecutable="client")))
            for role in ("echo", "unused"):
                service = bundle + f"XPCServices/{role}.xpc/"
                archive.write(worker, service + "worker")
                archive.writestr(service + "Info.plist", plistlib.dumps(dict(
                    CFBundleIdentifier="org.test." + role, CFBundleExecutable="worker",
                    CFBundlePackageType="XPC!", XPCService={})))
        command = [sys.executable, "-B", ROOT / "tools/ipa.py", "--library", directory / "apps", "open",
                   package, "--trace-services", "--headless", "--timeout-ms", "30000"]
        if args.sysroot:
            command.extend(["--sysroot", args.sysroot])
        run = subprocess.run(command, capture_output=True, timeout=60)
        log = run.stderr.decode(errors="replace")
        starts = re.findall(r"service-start pid=(\d+) name=([\w.-]+)", log)
        if (run.returncode or len(starts) != 1 or starts[0][1] != "org.test.echo"
                or "org.test.unused" not in log or "service-lookup route=session name=org.test.echo" not in log
                or f"service-exit pid={starts[0][0]} " not in log):
            raise RuntimeError(f"unexpected service lifecycle, exit {run.returncode}\n{log}")
        print(log.strip())


if __name__ == "__main__":
    main()
