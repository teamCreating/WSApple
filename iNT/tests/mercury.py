"""Exercise the installed 24C69 Mercury model in a standalone iOS application.

Run with a prepared phone sysroot containing the Mercury appex and OS volume
usr/lib/usd/usd resources. The default test also loads the real shaders and
textures and verifies the resolved BMP with Mercury's default unbound darkTex.
--dark-texture binds the optional map on mesh five. --phone-surface verifies
the full-size 24C69 IOSurface resolve. --preview-only runs PosterBoard's
view-to-image path without a Metal device or model assets. No pre-existing
app home is used.
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile

from bridge import BUILD, METAL_FLAGS, ROOT, build_library
from gpu_bundle import build_metal

# Original 24C69 points and triangulated index counts. ModelIO may return the
# meshes in a different order. Validate identities as well as the total.
MESHES = {
    "_2A": (4218, 24408), "_2B": (4545, 26400), "_2C": (2860, 16512),
    "_7A": (5183, 30240), "_7B": (3332, 19296), "_7C": (4672, 26970),
}


def check_render(root, output, dark_texture, phone_surface):
    trace = (root / "trace.log").read_bytes()
    if b"iUWPGPU rejected" in trace or b"iUWPGPU execution failed" in trace:
        raise SystemExit("Mercury GPU work rejected")
    bindings = re.findall(rb"iUWPGPU fragment texture index=(\d+) format=(\d+)", trace)
    expected = [(5, 10), (0, 10), (1, 10), (2, 10), (3, 80), (4, 80)]
    if dark_texture:
        expected.append((11, 10))
    expected.append((11, 0))
    if [(int(slot), int(fmt)) for slot, fmt in bindings] != expected:
        raise SystemExit(f"Unexpected Mercury texture bindings: {bindings}")
    if trace.count(b"iUWPGPU sample upload 128x128 levels=8") != int(dark_texture):
        raise SystemExit("Unexpected upload count for darkTex")
    if phone_surface and b"iUWPGPU surface 1170x2532 format=1111970369 " not in trace:
        raise SystemExit("Expected a full-size BGRA IOSurface resolve")
    batch = re.search(rb"iUWPGPU batch draws=6 bytes=\d+ status=0\b", trace)
    if not batch or b"iUWPGPU commit encoders=1 drawable=0 status=4" not in trace[batch.end():]:
        raise SystemExit("Expected one completed Mercury encoder with six draws")
    draws = re.findall(rb"iUWPGPU draw vertices=(\d+) status=0", trace)
    if sorted(map(int, draws)) != sorted(n for _, n in MESHES.values()):
        raise SystemExit("Expected all six indexed GPU draws to complete")
    size = (1170, 2532) if phone_surface else (320, 480)
    match = re.search(rb"Celosia MSAA=2 colored=(\d+) total=(\d+)", output)
    if not match or int(match[2]) != size[0] * size[1]:
        raise SystemExit("No completed 2x MSAA Celosia readback")
    bmp = (root / "render.bmp").read_bytes()
    offset, _, width, height, planes, bits, compression = struct.unpack_from("<IIiiHHI", bmp, 10)
    if bmp[:2] != b"BM" or (width, abs(height), planes, bits, compression) != (*size, 1, 32, 0):
        raise SystemExit("Unexpected display capture format")
    pixels = bmp[offset:]
    if len(pixels) != width * abs(height) * 4:
        raise SystemExit("Truncated display capture")
    colors = set()
    colored = 0
    for i in range(0, len(pixels), 4):
        rgb = pixels[i:i + 3]
        if max(rgb) - min(rgb) > 12:
            colored += 1
            colors.add(rgb)
    if colored != int(match[1]) or colored < width * abs(height) // 10 or len(colors) < 256:
        raise SystemExit(f"Unexpected display capture: {colored} chromatic pixels, {len(colors)} colors")
    print(f"Display colored={colored} distinct={len(colors)}")


def check_resources(options):
    plugins = options.sysroot / "usr/lib/usd/usd"
    if not (plugins / "plugInfo.json").is_file() or not (plugins / "usdHydra/resources/generatedSchema.usda").is_file():
        raise SystemExit("The sysroot needs the 24C69 OS volume's usr/lib/usd/usd resource tree")
    bundle = options.sysroot / "System/Library/ExtensionKit/Extensions/MercuryPosterExtension.appex"
    digest = hashlib.sha256((bundle / "petals.usdc").read_bytes()).hexdigest()
    if digest != "82db6005a414dcd23586025f51951f6b23d6aea2a80c14f8212a6b6ae70fcba4":
        raise SystemExit("Expected the 24C69 Mercury petals.usdc")


def run(options, root):
    if not options.preview_only:
        check_resources(options)
    tests = ROOT / "tests"
    runtime, app, home = root / "Runtime", root / "App", root / "Home"
    home.mkdir()
    command = [options.host, "--sysroot", options.sysroot, "--home", home,
               "--bundle-id", "org.iuwp.mercury", "--instruction-limit", "15000000000", "--trace"]
    env = dict(os.environ)
    inputs = [tests / "gpu/libSystem.tbd", tests / "gpu/objc.tbd", tests / "system/CoreFoundation.tbd",
              tests / "system/Foundation.tbd", tests / "system/Metal.tbd"]
    name, source, flags = "petals", "tests/gpu/mercury/petals.m", METAL_FLAGS
    if options.preview_only:
        name, source = "preview", "tests/gpu/atx/preview.m"
        flags = (*METAL_FLAGS, "-DIUWP_CPU_PREVIEW")
        inputs.extend([tests / "system/IOSurface.tbd", tests / "system/CoreVideo.tbd",
                       *sorted((tests / "gpu/atx").glob("*.tbd"))])
        command += ["--display", "144x72"]
    elif options.model_only:
        command += ["--guest-env", "IUWP_MERCURY_MODEL_ONLY=1"]
    else:
        build_metal(output_directory=runtime)
        shutil.copyfile(options.runtime / "iUWPUIKit.dylib", runtime / "iUWPUIKit.dylib")
        env["WSM_REIMS_DLL"] = str(options.dll.resolve(strict=True))
        if options.phone_surface:
            inputs.append(tests / "system/IOSurface.tbd")
            flags = (*METAL_FLAGS, "-DIUWP_MERCURY_PHONE_SURFACE")
        command += ["--uikit-runtime", runtime, "--display", "390x844@3" if options.phone_surface else "320x480",
                    "--frame", root / "render.bmp", "--guest-env", "IUWP_GPU_TRACE=1"]
        if options.dark_texture:
            command += ["--guest-env", "IUWP_MERCURY_DARK_TEXTURE=1"]
    build_library(name, [source, "src/guest/present.c"], inputs, flags,
                  executable=True, output_directory=app)
    with (root / "trace.log").open("wb") as log:
        result = subprocess.run([*command, app / name], env=env,
                                stdout=subprocess.PIPE, stderr=log, timeout=120)
    if options.output:
        (root / "stdout.log").write_bytes(result.stdout)
    print(result.stdout.decode(errors="replace"), end="")
    if options.preview_only:
        trace = (root / "trace.log").read_bytes()
        markers = [b"poster CPU device=nil", *(f"poster {s}x UIKit {48*s}x{24*s} ".encode() for s in (1, 2, 3))]
        if (result.returncode or any(marker not in result.stdout for marker in markers) or
                b"snapshot-format=bitmap applied=1" not in trace):
            print(trace[-1200:].decode(errors="replace"))
            raise SystemExit(f"PosterBoard CPU preview failed (exit {result.returncode})")
        return
    rows = re.findall(rb"mesh=(\S+) vertices=(\d+) indices=(\d+)", result.stdout)
    actual = {name.decode(): (int(vertices), int(indices)) for name, vertices, indices in rows}
    if result.returncode or b"ModelIO asset=1 meshes=6" not in result.stdout or len(rows) != 6 or actual != MESHES:
        trace = (root / "trace.log").read_bytes().splitlines()
        hints = [line for line in trace if any(key in line for key in
                 (b"file-extension=", b"petals.usdc", b"iUWPGPU rejected", b"stop pc="))]
        print(b"\n".join(hints[-6:] + trace[-3:]).decode(errors="replace"))
        raise SystemExit(f"Mercury probe failed (exit {result.returncode})")
    if not options.model_only:
        check_render(root, result.stdout, options.dark_texture, options.phone_surface)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sysroot", type=Path)
    parser.add_argument("--host", type=Path, default=BUILD / "iuwp.exe")
    parser.add_argument("--runtime", type=Path, default=BUILD / "Runtime")
    parser.add_argument("--dll", type=Path, default=BUILD / "wsm_reims.dll")
    component = parser.add_mutually_exclusive_group()
    component.add_argument("--model-only", action="store_true", help="Only import and verify the mesh buffers")
    component.add_argument("--dark-texture", action="store_true", help="Use the darkTex binding on the fifth mesh")
    component.add_argument("--preview-only", action="store_true", help="Verify 1x, 2x and 3x CPU PosterBoard previews")
    parser.add_argument("--output", type=Path, help="Keep the isolated app, home and trace in a new directory")
    parser.add_argument("--phone-surface", action="store_true", help="Resolve to the phone's 1170x2532 BGRA IOSurface")
    args = parser.parse_args()
    if args.phone_surface and (args.model_only or args.preview_only):
        parser.error("--phone-surface requires the Mercury render test")
    if args.output:
        args.output.mkdir(parents=True)
        run(args, args.output.resolve())
    else:
        with tempfile.TemporaryDirectory() as directory:
            run(args, Path(directory))
