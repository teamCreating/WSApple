"""Exercise the optional shared Vulkan backend with a translated iOS client."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from PIL import Image

from ipa import BUILD, HOST


class GPU(unittest.TestCase):
    def test_render_pass(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "render.bmp"
            cmd = [args.host, "--sysroot", args.sysroot, "--display", "320x480", "--frame", path,
                   "--trace", BUILD / "gpu"]
            env = os.environ.copy()
            env.pop("WSM_REIMS_DLL", None)
            p = subprocess.run(cmd, env=env, capture_output=True, timeout=30)
            self.assertEqual(p.returncode, 2, p.stderr[-1200:])
            self.assertFalse(path.exists())
            env["WSM_REIMS_DLL"] = str(args.dll.resolve(strict=True))
            p = subprocess.run(cmd, env=env, capture_output=True, timeout=45)
            self.assertEqual(p.returncode, 0, p.stderr[-1200:])
            self.assertIn(b"GPU Vulkan clear 321x241 status=0", p.stderr)
            with Image.open(path, formats=["BMP"]) as image:
                self.assertEqual(image.size, (321, 241))
                self.assertEqual(image.getcolors(1), [(321 * 241, (51, 102, 153))])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sysroot", type=Path)
    parser.add_argument("dll", type=Path)
    parser.add_argument("--host", type=Path, default=HOST)
    args, rest = parser.parse_known_args()
    unittest.main(argv=[__file__, *rest])
