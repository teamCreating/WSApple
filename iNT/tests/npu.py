"""Run the iNT client against a small static network on a real NPU."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np
import openvino as ov
from openvino import opset13 as op

from ld64 import ROOT, linker

BUILD = ROOT / "build"
MODEL = BUILD / "npu-probe.xml"


def build_client(system):
    zig = ROOT / ".venv/Lib/site-packages/ziglang/zig.exe"
    flags = [zig, "cc", "-target", "aarch64-ios", "-c", "-O2", "-ffreestanding",
             "-mno-red-zone", "-fno-stack-protector"]
    if not system:
        flags.append("-fvisibility=hidden")
    client, probe = BUILD / "npu-client.o", BUILD / "npu-probe.o"
    subprocess.run([*flags, ROOT / "src/guest/npu.c", "-o", client], check=True)
    subprocess.run([*flags, *([] if system else ["-DFREESTANDING"]), ROOT / "tests/npu.c",
                    "-o", probe], check=True)
    guest = BUILD / ("npu-system" if system else "npu-probe")
    subprocess.run([*linker(), "-arch", "arm64", "-platform_version", "ios", "17.0", "17.0",
                    "-fixup_chains" if system else "-no_fixup_chains", "-e", "_main",
                    "-o", guest, probe, client, *([ROOT / "tests/system/libSystem.tbd"] if system else [])],
                   check=True)
    return guest


def run(*args, expected=0):
    p = subprocess.run([BUILD / "iuwp.exe", *args], capture_output=True, timeout=60)
    if p.returncode != expected:
        raise RuntimeError(f"{p.args} exited {p.returncode}, expected {expected}\n{p.stderr.decode(errors='replace')}")
    return p.stderr


def run_installed(sysroot):
    from ipa import package

    with tempfile.TemporaryDirectory() as tmp:
        archive = Path(tmp) / "npu.ipa"
        identifier = "org.iuwp.npu.client"
        package(archive, identifier, image=build_client(True).read_bytes())
        cli = [sys.executable, ROOT / "tools/ipa.py", "--library", Path(tmp) / "apps"]
        subprocess.run([*cli, "install", archive], check=True, timeout=30)
        subprocess.run([*cli, "run", "--sysroot", sysroot, "--npu-model", MODEL, identifier],
                       check=True, timeout=60)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sysroot", type=Path, help="also test with the original iOS libSystem")
    args = parser.parse_args()
    guest = build_client(False)
    run(guest, "disabled")
    run("--npu-model", expected=125)
    run("--npu-model", MODEL, "--npu-model", MODEL, guest, expected=125)
    run("--npu-model", MODEL, "--boot", expected=125)
    with tempfile.TemporaryDirectory() as tmp:
        run("--npu-model", Path(tmp) / "missing.onnx", guest, expected=125)
        invalid = Path(tmp) / "invalid.xml"
        invalid.write_text("<invalid/>", encoding="utf-8")
        run("--npu-model", invalid, guest, expected=125)
    x = op.parameter([1, 16], np.float32)
    weights = op.constant(np.arange(128, dtype=np.float32).reshape(16, 8) / 16)
    network = op.relu(op.matmul(x, weights, False, False))
    ov.save_model(ov.Model([network], [x]), MODEL)
    multiple = BUILD / "npu-multiple.xml"
    ov.save_model(ov.Model([network, x], [x]), multiple)
    if b"one input and one output" not in run("--npu-model", multiple, guest, expected=125):
        raise RuntimeError("expected multi-output rejection")
    if not any(d.split(".")[0] == "NPU" for d in ov.Core().available_devices):
        raise RuntimeError("hardware validation requires an OpenVINO NPU device")
    log = run("--npu-model", MODEL, guest)
    if b"NPU device=NPU" not in log:
        raise RuntimeError(f"missing NPU execution device in {log!r}")
    print(log.decode().strip())
    if args.sysroot:
        run_installed(args.sysroot)
        print("Installed iOS libSystem NPU client passed")
    print("ARM64 NPU inference passed")


if __name__ == "__main__":
    main()
