"""Build and package the iOS system-mode iUWPGPU.bundle plug-in."""
import argparse
import plistlib
from pathlib import Path
import subprocess
import tempfile

from ld64 import ROOT, linker

BUILD = ROOT / "build"
ZIG = ROOT / ".venv/Lib/site-packages/ziglang/zig.exe"


def build_metal(*, output_directory=BUILD / "Runtime", zig=ZIG, darwin_linker=None):
    name = "iUWPGPU"
    folder = output_directory.resolve() / (name + ".bundle")
    folder.mkdir(exist_ok=True, parents=True)
    inputs = sorted((ROOT / "tests/gpu").glob("*.tbd"))
    link = [str(darwin_linker), "-flavor", "darwin"] if darwin_linker else linker()
    with tempfile.TemporaryDirectory(dir=folder) as tmp:
        objects = []
        binary = Path(tmp) / name
        for unit in ("src/guest/metal.m", "src/guest/present.c"):
            obj = Path(tmp) / (Path(unit).stem + ".o")
            subprocess.run([str(zig), "clang", "-target", "arm64-apple-ios17.0",
                            "-isystem", Path(zig).parent / "lib/include", "-ffreestanding",
                            "-fblocks", "-mno-red-zone", "-fno-stack-protector", "-O2",
                            "-Wall", "-Wextra", "-Werror", "-DIUWP_SYSTEM_GPU=1",
                            "-c", unit, "-o", obj], cwd=ROOT, check=True)
            objects.append(obj)
        subprocess.run([*link, "-arch", "arm64", "-platform_version", "ios", "17.0", "17.0",
                        "-bundle", "-fixup_chains", "-adhoc_codesign", "-o", binary,
                        *objects, *inputs], cwd=ROOT, check=True)
        binary.replace(folder / name)
    info = dict(CFBundleExecutable=name, CFBundleIdentifier="org.iuwp.gpu", CFBundleName=name,
                CFBundlePackageType="BNDL", CFBundleSupportedPlatforms=["iPhoneOS"],
                **{"CFBundleVersion": "1"}, NSPrincipalClass="IUWPGPUDevice")
    (folder / "Info.plist").write_bytes(plistlib.dumps(info))
    print(f"Built {folder / name}")
    return folder


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-directory", type=Path, default=BUILD / "Runtime")
    parser.add_argument("--zig", type=Path, default=ZIG)
    parser.add_argument("--rust-lld", type=Path)
    options = parser.parse_args()
    build_metal(output_directory=options.output_directory, zig=options.zig.resolve(),
                darwin_linker=options.rust_lld.resolve() if options.rust_lld else None)
