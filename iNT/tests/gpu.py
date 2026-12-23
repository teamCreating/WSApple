"""Exercise the optional shared Vulkan backend with a translated iOS client."""
import argparse
import os
import shutil
from pathlib import Path
import subprocess
import tempfile
import unittest

from PIL import Image

from ipa import BUILD, HOST


class GPU(unittest.TestCase):
    def test_metal(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            runtime = root / "Runtime"
            for folder in (runtime, root / "home", root / "App"):
                folder.mkdir()
            shutil.copyfile(BUILD / "Runtime/iUWPUIKit.dylib", runtime / "iUWPUIKit.dylib")
            for name in ("metal", "metalpass"):
                shutil.copyfile(BUILD / name, root / "App" / name)
            shaders = Path(__file__).resolve().parents[2] / "wsm/target/reims-vgpu/tests/shaders"
            for name in ("render_small.metallib", "render_flat.metallib"):
                shutil.copyfile(shaders / name, root / "App" / name)

            def launch(program, code, enabled=True, frame=None):
                env = os.environ.copy()
                env.pop("WSM_REIMS_DLL", None)
                if enabled:
                    env["WSM_REIMS_DLL"] = str(args.dll.resolve(strict=True))
                command = [args.host, "--sysroot", args.sysroot, "--home", root / "home",
                                    "--bundle-id", "org.iuwp.metal", "--uikit-runtime", runtime,
                                    "--display", "320x480", "--trace"]
                if frame is None:
                    command += ["--window"]
                if frame is not None:
                    command += ["--frame", frame]
                command += [root / "App" / program]
                p = subprocess.run(command,
                                   env=env, capture_output=True, timeout=45)
                self.assertEqual(p.returncode, code, (p.stdout, p.stderr[-1600:]))
                return p

            self.assertIn(b"Metal device unavailable", launch("metal", 1).stderr)
            plugin = runtime / "iUWPGPU.bundle"
            shutil.copytree(BUILD / "Runtime" / plugin.name, plugin)
            self.assertIn(b"Metal device unavailable", launch("metal", 1, enabled=False).stderr)
            self.assertIn(b"Metal device available", launch("metal", 0).stdout)
            capture = root / "metalpass.bmp"
            result = launch("metalpass", 0, frame=capture)
            self.assertEqual(result.stderr.count(b"iUWPGPU draw vertices=3 status=0"), 19)
            self.assertEqual(result.stderr.count(b"sample upload 2x2 levels=2 bytes=20 success=1"), 2)
            # The guest checks precompiled, specialized and sampled readbacks.
            self.assertIn(b"GPU Vulkan clear 37x19 status=0", result.stderr)
            self.assertIn(b"iUWPGPU nextDrawable 37.0x19.0 format=80", result.stderr)
            self.assertIn(b"iUWPGPU commit encoders=2 drawable=0 status=4", result.stderr)
            with Image.open(capture, formats=["BMP"]) as image:
                self.assertEqual(image.size, (37, 19))
                # Earlier offscreen passes were solid red and solid cyan.
                expected = Image.new("RGB", image.size, (255, 0, 0))
                expected.paste((0, 255, 255), (3, 5, 10, 9))
                self.assertEqual(image.tobytes(), expected.tobytes())
            image = plugin / "iUWPGPU"
            data = bytearray(image.read_bytes())
            data[4096] ^= 1
            image.write_bytes(data)
            self.assertIn(b"invalid Metal bundle image", launch("metal", 125).stderr)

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
