"""Test plain and signed ARM64 C++ unwind frames with original iOS system libraries."""
import argparse
import itertools
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from ld64 import ROOT, linker
from taplamp import ZIG

sys.path.insert(0, str(ROOT))
from tools.ipa import default_host


class Unwind(unittest.TestCase):
    def test_cpp_unwind(self):
        system = ROOT / "tests/system"
        with tempfile.TemporaryDirectory() as tmp:
            modes = ("none", "pac-ret+b-key")
            objects = {}
            for role, mode in itertools.product(("thrower", "handler"), modes):
                obj = Path(tmp) / f"{role}-{mode}.o"
                defines = ["-DUNWIND_THROWER"] if role == "thrower" else []
                subprocess.run([ZIG, "clang", "-target", "arm64-apple-ios17.0", "-O2", "-fexceptions",
                                "-fno-stack-protector", f"-mbranch-protection={mode}", *defines, "-c",
                                system / "unwind.cpp", "-o", obj], check=True, timeout=30)
                objects[role, mode] = obj
            for thrower, handler in itertools.product(modes, repeat=2):
                with self.subTest(thrower=thrower, handler=handler):
                    exe = Path(tmp) / f"unwind-{thrower}-{handler}"
                    subprocess.run([*linker(), "-arch", "arm64", "-platform_version", "ios", "17.0", "17.0",
                                    "-fixup_chains", "-o", exe, "-e", "_main", objects["thrower", thrower],
                                    objects["handler", handler], system / "libSystem.tbd",
                                    system / "cxx.tbd"], check=True, timeout=30)
                    p = subprocess.run([HOST, "--sysroot", SYSROOT, exe], capture_output=True, timeout=20)
                    print(f"thrower={thrower} handler={handler} exit={p.returncode}", flush=True)
                    self.assertEqual(p.returncode, 0, p.stderr[-1000:])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sysroot", type=Path)
    parser.add_argument("--host", type=Path, default=default_host())
    options, rest = parser.parse_known_args()
    HOST, SYSROOT = options.host, options.sysroot
    unittest.main(argv=[sys.argv[0], *rest])
