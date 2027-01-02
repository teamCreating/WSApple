"""Exercise the optional shared Vulkan backend with a translated iOS client."""
import argparse
import ctypes
import os
import re
import shutil
import struct
from pathlib import Path
import subprocess
import tempfile
import unittest

from PIL import Image

from ipa import BUILD, HOST


class GPU(unittest.TestCase):
    def client(self):
        dll = ctypes.CDLL(str(args.dll.resolve(strict=True)))
        ptr, word = ctypes.c_void_p, ctypes.c_uint32
        dll.wsm_reims_client_v1.restype = ptr
        dll.wsm_reims_close_v1.argtypes = [ptr]
        dll.wsm_reims_close_v1.restype = None
        command = dll.wsm_reims_command_v1
        command.argtypes = [ptr, word, word, word, ptr, word, word, word, ptr]
        command.restype = word
        client = dll.wsm_reims_client_v1()
        self.assertTrue(client)
        self.addCleanup(dll.wsm_reims_close_v1, client)
        return client, command

    def test_compute_pipeline(self):
        client, command = self.client()
        shaders = Path(__file__).resolve().parents[2] / "wsm/target/reims-vgpu/tests/shaders"

        def send(op, a=0, b=0, data=b""):
            return command(client, op, a, b, data, len(data), 0, 0, None)

        lib = send(1, data=(shaders / "compute_add.metallib").read_bytes())
        fn = send(2, lib, data=b"add_one")
        self.assertEqual(fn >> 28, 3)
        self.assertFalse(send(3, lib))
        self.assertFalse(send(3, fn, data=b"x"))
        state = send(3, fn)
        self.assertTrue(state)
        self.assertTrue(send(5, lib) and send(5, fn))
        self.assertFalse(send(3, fn))
        self.assertFalse(send(11, state, 0))
        self.assertGreater(send(11, state, 1), 1)
        self.assertGreater(send(11, state, 2), 1)
        self.assertEqual(send(11, state, 3), 1)
        self.assertEqual([send(11, state, q) - 1 for q in range(4, 8)], [3, 1, 0, 0])
        self.assertFalse(send(11, state, 8))
        self.assertTrue(send(5, state))
        self.assertFalse(send(11, state, 1))

    def test_compute_dispatch(self):
        client, command = self.client()
        shaders = Path(__file__).resolve().parents[2] / "wsm/target/reims-vgpu/tests/shaders"

        def pipeline(file, name):
            blob = (shaders / f"compute_{file}.metallib").read_bytes()
            lib = command(client, 1, 0, 0, blob, len(blob), 0, 0, None)
            fn = command(client, 2, lib, 0, name, len(name), 0, 0, None)
            state = command(client, 3, fn, 0, None, 0, 0, 0, None)
            self.assertTrue(state)
            return state

        def run(state, packet, arena, groups=0):
            return command(client, 17, state, groups, packet, len(packet), len(arena)//4, 1, arena)

        pack = lambda *args: struct.pack("<6I", *args)
        dims = pack(4, 1, 1, 4, 1, 1)
        out, src = (pack(1, i, 16, 0, 0, 0) for i in (0, 1))
        add = pipeline("add", b"add_one")
        initial = struct.pack("<8I", 0, 0, 0, 0, 8, 9, 10, 11)
        arena = ctypes.create_string_buffer(initial, len(initial))
        for bad in (dims + out, dims + src + src, dims + src + out + b"x",
                    dims + out + pack(1, 1, 17, 0, 0, 0), pack(4, 1, 1, 0, 1, 1) + out + src,
                    pack(4, 1, 1, 4096, 1, 1) + out + src):
            self.assertFalse(run(add, bad, arena))
            self.assertEqual(arena.raw, initial)
        self.assertTrue(run(add, dims + out + src, arena))
        self.assertEqual(struct.unpack("<8I", arena.raw), (9, 10, 11, 12, 8, 9, 10, 11))
        # Slot 1 owns the allocation. Slot 0 writes the second half.
        storage = pack(1, 1, 32, 0, 0, 0)
        alias = pack(1, 0, 0, 2, 16, 0)
        for bad in (alias + storage, storage + pack(1, 0, 0, 2, 32, 0),
                    storage + pack(1, 0, 16, 2, 16, 0), storage + pack(1, 0, 0, 3, 16, 0)):
            self.assertFalse(run(add, dims + bad, arena))
        self.assertTrue(run(add, dims + storage + alias, arena))
        self.assertEqual(struct.unpack("<8I", arena.raw), (9, 10, 11, 12, 10, 11, 12, 13))
        arena.raw = initial
        reverse = pipeline("tgmem", b"tg_reverse")
        packet = pack(1, 1, 1, 4, 1, 1) + out + pack(3, 0, 16, 0, 0, 0)
        self.assertTrue(run(reverse, packet, arena, 1))
        self.assertEqual(struct.unpack("<4I", arena.raw[:16]), (9, 6, 3, 0))
        write = pipeline("texwrite", b"tex_write")
        grid = pack(3, 2, 1, 2, 1, 1)
        self.assertFalse(run(write, grid + pack(2, 0, 20, 70, 3, 2), arena))
        self.assertTrue(run(write, grid + pack(2, 0, 24, 70, 3, 2), arena))
        self.assertEqual(arena.raw[:24], b"".join(bytes([x, y, 128, 255]) for y in range(2) for x in range(3)))
        self.assertEqual(arena.raw[24:], initial[24:])

    def test_compressed_samples(self):
        client, command = self.client()

        def upload(fmt, w, h, data, levels=1):
            return command(client, 9, w | h << 16, fmt | levels << 16, data, len(data), 0, 0, None)

        # ASTC constant-color block, cropped edge blocks and one smaller mip.
        block = bytes.fromhex("fcfdffffffffffff ffff 0000 0000 ffff")
        for fmt in (190, 208):
            self.assertTrue(upload(fmt, 7, 5, block * 3, 2))
            self.assertFalse(upload(fmt, 7, 5, block * 2, 2))
        for fmt in (191, 209, 226):
            self.assertFalse(upload(fmt, 6, 6, block))
        for fmt in range(160, 168):
            self.assertTrue(upload(fmt, 4, 4, bytes(32)))
            self.assertFalse(upload(fmt, 4, 4, bytes(8)))
            self.assertFalse(upload(fmt, 3, 4, bytes(32)))

    def test_invalid_resident_draws(self):
        client, command = self.client()
        wh = (4).to_bytes(4, "little") + (4).to_bytes(4, "little")
        target = command(client, 6, 80, 0, wh, len(wh), 0, 0, None)
        self.assertTrue(target)
        clear = bytes(32)
        # Bad handle, bad load action (>2), bad draw count (>128), short header, trailing bytes.
        for handle, b, body in ((0, 2, clear), (target, 3, clear), (target, (129 << 8) | 2, clear),
                                (target, 2, bytes(31)), (target, 2, clear + b"\x00"),
                                (target, (1 << 8) | 2, clear + bytes(4))):
            with self.subTest(handle=handle, b=b, length=len(body)):
                self.assertFalse(command(client, 12, handle, b, body, len(body), 0, 0, None))
        # Valid clear-only pass on resident target, then release.
        self.assertTrue(command(client, 12, target, 2, clear, len(clear), 0, 0, None))
        self.assertTrue(command(client, 5, target, 0, None, 0, 0, 0, None))
        self.assertFalse(command(client, 12, target, 2, clear, len(clear), 0, 0, None))

    def test_multisample_resolve(self):
        client, command = self.client()
        shaders = Path(__file__).resolve().parents[2] / "wsm/target/reims-vgpu/tests/shaders"

        def send(op, a, b, data):
            return command(client, op, a, b, data, len(data), 0, 0, None)

        def function(name):
            library = send(1, 0, 0, (shaders / (name + ".metallib")).read_bytes())
            return send(2, library, 0, name.encode())

        vertex, fragment = function("render_small"), function("render_flat")
        wh = struct.pack("<2I", 8, 8)
        target = send(6, 81, 0, wh)
        self.assertTrue(target)
        self.assertTrue(send(9, 8 | (8 << 16), 81 | (1 << 16), bytes(8 * 8 * 4)))
        descriptor = struct.pack("<12I", 15, 0, 1, 0, 0, 1, 0, 0, 250, 0, 0, 81)
        for bad in (b"\x00", struct.pack("<I", 3), struct.pack("<II", 4, 0)):
            self.assertFalse(send(3, vertex, fragment, descriptor + bad))
            self.assertFalse(send(6, 250, 0, wh + bad))

        for samples in (2, 4):
            count = struct.pack("<I", samples)
            pipeline = send(3, vertex, fragment, descriptor + count)
            depth = send(6, 250, 0, wh + count)
            self.assertTrue(pipeline and depth)

            def draw(z, clear, red, green):
                state = struct.pack("<6d4Q6I", 0, 0, 8, 8, 0, 1, 0, 0, 8, 8, 3, 0, 3, 24, 24, 0)
                raster = [0] * 34
                raster[:2] = [1, 1]  # Less, write enabled
                raster[20:25] = [z, 250, 1, clear, 0x3f800000]
                raster[27] = 1
                # Left edge crosses the centre of column two.
                args = struct.pack("<II4fII4f", 0, 16, -.375, -1, 4, 4, 0, 16, red, green, 0, 1)
                body = state + struct.pack("<34I", *raster) + args
                return struct.pack("<II", pipeline, len(body)) + body

            clear = struct.pack("<4d", 0, 0, 0, 1)
            first = draw(depth, 1, .5, 0)
            wrong = send(6, 250, 0, wh)
            self.assertTrue(wrong)
            self.assertFalse(send(12, target, 258, clear + draw(wrong, 1, .5, 0)))
            self.assertFalse(send(12, target, 257, clear + first))  # no previous samples to load
            # A second triangle at the same depth must not overwrite the first.
            self.assertTrue(send(12, target, 514, clear + first + draw(depth, 0, 0, 1)))
            pixels = ctypes.create_string_buffer(8 * 8 * 4)
            self.assertTrue(command(client, 7, target, 0, None, 0, 8, 8, pixels))
            for i, (b, g, r, a) in enumerate(struct.iter_unpack("4B", pixels.raw)):
                self.assertEqual((b, g, a), (0, 0, 255))
                # sRGB encoding of linear values 0, 0.25 and 0.5.
                self.assertAlmostEqual(r, (0, 0, 137, 188, 188, 188, 188, 188)[i % 8], delta=2)

    def test_stencil8_target(self):
        client, command = self.client()
        w, h = 63, 17
        handle = command(client, 6, 253, 0, struct.pack("<II", w, h), 8, 0, 0, None)
        self.assertTrue(handle)
        arena = ctypes.create_string_buffer(4*w*h)
        expected = bytes(i % 251 for i in range(w*h))
        arena[:w*h] = expected
        self.assertTrue(command(client, 8, handle, 0, None, 0, w, h, arena))
        ctypes.memset(arena, 0, len(arena))
        self.assertTrue(command(client, 7, handle, 0, None, 0, w, h, arena))
        self.assertEqual(arena.raw[:w*h], expected)
        self.assertTrue(command(client, 5, handle, 0, None, 0, 0, 0, None))

    def test_rg16_float_target(self):
        client, command = self.client()
        w, h = 64, 64
        handle = command(client, 6, 65, 0, struct.pack("<II", w, h), 8, 0, 0, None)
        self.assertTrue(handle)
        arena = ctypes.create_string_buffer(4*w*h)
        arena.raw = struct.pack("<2e", -0.5, 2.0) * (w*h)
        expected = arena.raw
        self.assertTrue(command(client, 8, handle, 0, None, 0, w, h, arena))
        ctypes.memset(arena, 0, len(arena))
        self.assertTrue(command(client, 7, handle, 0, None, 0, w, h, arena))
        self.assertEqual(arena.raw, expected)
        clear = struct.pack("<4d", 1.5, -0.25, 0.125, 0.5)
        self.assertTrue(command(client, 12, handle, 2, clear, len(clear), 0, 0, None))
        self.assertTrue(command(client, 7, handle, 0, None, 0, w, h, arena))
        self.assertEqual(arena.raw, struct.pack("<2e", 1.5, -0.25) * (w*h))
        self.assertTrue(command(client, 5, handle, 0, None, 0, 0, 0, None))

    def test_half_float_targets(self):
        client, command = self.client()

        def target(w, h, hint=0):
            return command(client, 6, 115, hint, struct.pack("<II", w, h), 8, 0, 0, None)

        self.assertFalse(target(4096, 4096))
        self.assertFalse(target(32, 32, 1))
        for w, h in ((494, 494), (512, 512), (8193, 1)):
            handle = target(w, h)
            self.assertTrue(handle)
            arena = ctypes.create_string_buffer(8*w*h)
            size = (2*w, h) if w <= 8192 else (w, 2*h)
            self.assertFalse(command(client, 7, handle, 0, None, 0, w, h, arena))
            self.assertFalse(command(client, 8, handle, 115, None, 0, w, h, arena))
            arena.raw = struct.pack("<4e", -0.5, 0.25, 2.0, 1.0) * (w*h)
            self.assertTrue(command(client, 8, handle, 115, None, 0, *size, arena))
            expected = arena.raw
            ctypes.memset(arena, 0, len(arena))
            self.assertTrue(command(client, 7, handle, 115, None, 0, *size, arena))
            self.assertEqual(arena.raw, expected)
            clear = struct.pack("<4d", 1.5, -0.25, 0.125, 0.5)
            self.assertTrue(command(client, 12, handle, 2, clear, len(clear), 0, 0, None))
            self.assertTrue(command(client, 7, handle, 115, None, 0, *size, arena))
            self.assertEqual(arena.raw, struct.pack("<4e", 1.5, -0.25, 0.125, 0.5) * (w*h))
            self.assertTrue(command(client, 5, handle, 0, None, 0, 0, 0, None))

    def test_resident_pass_groups(self):
        client, command = self.client()
        wh = struct.pack("<II", 7, 3)
        first, second = [command(client, 6, 80, 0, wh, 8, 0, 0, None) for _ in range(2)]
        self.assertTrue(first and second)
        more = 1 << 31

        def draw(target, red, flags=more):
            data = struct.pack("<4d", red, 0, 0, 1)
            self.assertTrue(command(client, 12, target, flags | 2, data, len(data), 0, 0, None))

        def read(target, red):
            out = ctypes.create_string_buffer(84)
            self.assertTrue(command(client, 7, target, 0, None, 0, 7, 3, out))
            self.assertEqual(out.raw, bytes((0, 0, red, 255)) * 21)

        draw(first, 0)
        draw(second, 1)
        draw(first, 1, 0)
        read(first, 255)
        read(second, 255)
        draw(first, 0)
        read(first, 0)
        for i in range(34):
            draw(second, i % 2)
        self.assertTrue(command(client, 12, 0, more, None, 0, 0, 0, None))
        read(second, 255)
        draw(first, 1)
        self.assertTrue(command(client, 5, first, 0, None, 0, 0, 0, None))
        self.assertFalse(command(client, 12, first, more | 2, bytes(32), 32, 0, 0, None))

    def test_drawable_readback_order(self):
        client, command = self.client()
        for width in (37, 64):
            height = 5
            size = width * height * 4
            wh = struct.pack("<II", width, height)

            def draw(red):
                target = command(client, 6, 80, 1, wh, len(wh), 0, 0, None)
                self.assertTrue(target)
                clear = struct.pack("<4d", red, 0, 0, 1)
                self.assertTrue(command(client, 12, target, 2, clear, len(clear), 0, 0, None))
                return target

            def read(target, pixel):
                out = ctypes.create_string_buffer(size)
                self.assertTrue(command(client, 7, target, 0, None, 0, width, height, out))
                self.assertEqual(out.raw, pixel * (width * height))

            red, black = bytes.fromhex("0000ffff"), bytes.fromhex("000000ff")
            first = draw(1)
            read(first, red)
            read(first, red)
            second = draw(0)
            read(first, red)
            read(second, black)
            third = draw(1)
            pixels = black * (width * height)
            self.assertTrue(command(client, 8, third, 0, None, 0, width, height, pixels))
            read(third, black)
            fourth = draw(1)
            clear = struct.pack("<4d", 0, 0, 0, 1)
            self.assertTrue(command(client, 12, fourth, 2, clear, len(clear), 0, 0, None))
            read(fourth, black)
            for target in (first, second, third, fourth):
                self.assertTrue(command(client, 5, target, 0, None, 0, 0, 0, None))

    def test_invalid_stage_buffer_updates(self):
        client, command = self.client()
        data64 = bytes(64)
        data16 = b"\x01" * 16
        # Unknown handle and non-zero offset during creation must fail.
        self.assertFalse(command(client, 10, 9999, 0, data16, len(data16), 0, 0, None))
        self.assertFalse(command(client, 10, 0, 4, data16, len(data16), 0, 0, None))
        # Non-StageBuffer handle (ColorTarget attachment) must fail.
        wh = (4).to_bytes(4, "little") + (4).to_bytes(4, "little")
        target = command(client, 6, 80, 0, wh, len(wh), 0, 0, None)
        self.assertTrue(target)
        self.assertFalse(command(client, 10, target, 0, data16, len(data16), 0, 0, None))
        # Create valid 64-byte StageBuffer and check empty/OOB rejections.
        stage = command(client, 10, 0, 0, data64, len(data64), 0, 0, None)
        self.assertTrue(stage)
        self.assertFalse(command(client, 10, stage, 0, None, 0, 0, 0, None))
        self.assertFalse(command(client, 10, stage, 60, data16[:8], 8, 0, 0, None))
        self.assertFalse(command(client, 10, stage, 64, data16[:4], 4, 0, 0, None))
        # Valid in-place update returns the same handle.
        self.assertEqual(command(client, 10, stage, 16, data16, len(data16), 0, 0, None), stage)
        self.assertTrue(command(client, 5, stage, 0, None, 0, 0, 0, None))
        self.assertTrue(command(client, 5, target, 0, None, 0, 0, 0, None))

    def test_invalid_batches(self):
        client, command = self.client()
        pixel = ctypes.c_uint32(0xFE012345)
        for count, body in ((0, b""), (129, bytes(129 * 8)), (2, bytes(7)),
                            (1, bytes(4) + b"\xff" * 4), (1, bytes(9))):
            with self.subTest(count=count, length=len(body)):
                self.assertFalse(command(client, 4, count, 4, body, len(body), 1, 1, ctypes.byref(pixel)))
                self.assertEqual(pixel.value, 0xFE012345)

    def test_sample_chunks(self):
        client, command = self.client()
        chunk = 16 * 1024 * 1024
        pixels = ctypes.create_string_buffer(chunk)
        size = 2048 | (2049 << 16)
        descriptor = 80 | (1 << 16)
        continuation = (1 << 31) | chunk

        def upload(a, b, length):
            return command(client, 9, a, b, pixels, length, 0, 0, None)

        self.assertFalse(upload(size, descriptor, chunk - 1))
        handle = upload(size, descriptor, chunk)
        self.assertTrue(handle)
        self.assertFalse(upload(handle, continuation + 1, 8192))
        self.assertFalse(upload(handle, continuation, 8191))
        self.assertTrue(command(client, 5, handle, 0, None, 0, 0, 0, None))
        self.assertFalse(upload(handle, continuation, 8192))
        retry = upload(size, descriptor, chunk)
        self.assertTrue(retry)
        self.assertNotEqual(retry, handle)
        self.assertEqual(upload(retry, continuation, 8192), retry)
        self.assertFalse(upload(retry, continuation, 8192))
        self.assertTrue(command(client, 5, retry, 0, None, 0, 0, 0, None))

    def snapshot_probe(self, name, display):
        from bridge import build_library, METAL_FLAGS
        from gpu_bundle import build_metal

        tests = Path(__file__).resolve().parent
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            app, runtime, home = root / "App", root / "Runtime", root / "Home"
            home.mkdir()
            build_metal(output_directory=runtime)
            shutil.copyfile(args.runtime / "iUWPUIKit.dylib", runtime / "iUWPUIKit.dylib")
            frameworks = ("Foundation", "Metal", "IOSurface", "CoreFoundation", "CoreVideo")
            inputs = [tests / "gpu/libSystem.tbd", tests / "gpu/objc.tbd",
                      *(tests / "system" / f"{framework}.tbd" for framework in frameworks),
                      *sorted((tests / "gpu/atx").glob("*.tbd"))]
            build_library(name, [f"tests/gpu/atx/{name}.m", "src/guest/present.c"],
                          inputs, METAL_FLAGS, executable=True, output_directory=app)
            capture = root / "result.bmp"
            command = [args.host, "--sysroot", args.sysroot, "--home", home,
                       "--bundle-id", "org.iuwp.atx", "--uikit-runtime", runtime,
                       "--display", display, "--frame", capture, "--instruction-limit", "15000000000",
                       "--trace", "--guest-env", "IUWP_GPU_TRACE=1", app / name]
            result = subprocess.run(command, env=dict(os.environ, WSM_REIMS_DLL=str(args.dll.resolve(strict=True))),
                                    capture_output=True, timeout=90)
            diagnostics = [line for line in result.stderr.splitlines() if b"iUWPGPU " in line and
                           (b"rejected" in line or b"unrecognized" in line or b"failed" in line)]
            if result.returncode:
                self.fail(f"{name} exited with {result.returncode}\n" +
                          (result.stdout + b"\n".join(diagnostics) + b"\n" + result.stderr[-1000:]).decode(errors="replace"))
            with Image.open(capture) as frame:
                return result, frame.convert("RGB")

    def test_atx_roundtrip(self):
        result, frame = self.snapshot_probe("roundtrip", "320x480")
        self.assertEqual(result.stdout.count(b"ATX readback"), 4)
        thumbnail = next((line for line in result.stderr.splitlines()
                          if b"surface-method=0" in line and b"IOSurfaceWidth[4]=293 " in line), b"")
        for field in (b"in=676 ", b"IOSurfaceHeight[4]=633 ", b"IOSurfaceBytesPerRow[4]=1216 ",
                      b"IOSurfaceAllocSize[4]=778304 ", b"IOSurfaceMemoryRegion[9]", b"kr=0 "):
            self.assertIn(field, thumbnail)
        for size, length, row, rows in (("293x633", 196608, 1184, 159), ("1170x2532", 2981888, 4688, 633)):
            self.assertIn(f"import texture {size} format=204 bytes={length}".encode(), result.stderr)
            for action in ("write", "read"):
                self.assertIn(f"layout {action} level=0 slice=0 bytes={row} rows={rows}".encode(), result.stderr)
        self.assertEqual(frame.size, (320, 480))
        self.assertEqual(frame.getpixel((8, 8)), (255, 0, 0))
        self.assertEqual(frame.getpixel((311, 471)), (0, 255, 255))

    def test_poster_preview(self):
        result, frame = self.snapshot_probe("preview", "144x72")
        for scale in (1, 2, 3):
            for stage in ("UIKit", "ATX"):
                self.assertIn(f"poster {scale}x {stage} {48 * scale}x{24 * scale} ".encode(), result.stdout)
        self.assertEqual(frame.size, (144, 72))
        self.assertEqual(frame.getpixel((72, 36)), (255, 0, 255))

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
            for name in ("render_small.metallib", "render_flat.metallib",
                         "compute_add.metallib", "compute_texwrite.metallib"):
                shutil.copyfile(shaders / name, root / "App" / name)

            def launch(program, code, enabled=True, frame=None, extra=()):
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
                command += [*extra, root / "App" / program]
                p = subprocess.run(command,
                                   env=env, capture_output=True, timeout=45)
                self.assertEqual(p.returncode, code, (p.stdout, p.stderr[-1600:]))
                return p

            self.assertIn(b"Metal device unavailable", launch("metal", 1).stderr)
            plugin = runtime / "iUWPGPU.bundle"
            shutil.copytree(BUILD / "Runtime" / plugin.name, plugin)
            self.assertIn(b"Metal device unavailable", launch("metal", 1, enabled=False).stderr)
            self.assertIn(b"Metal device available", launch("metal", 0).stdout)
            launch("metalpass", 0, extra=("--guest-env", "IUWP_TEST_OFFSCREEN=1"))
            capture = root / "metalpass.bmp"
            result = launch("metalpass", 0, frame=capture, extra=("--wait-frames", "1"))
            self.assertIn(b"Sparse texture bind, nil and rebind passed", result.stdout)
            self.assertIn(b"iUWPGPU draw vertices=3 status=0", result.stderr)
            self.assertNotIn(b"iUWPGPU execution failed", result.stderr)
            self.assertIn(b"iUWPGPU batch draws=2 ", result.stderr)
            self.assertIn(b"iUWPGPU batch draws=128 ", result.stderr)
            # Slot 27 spans 128 draws at offset 16 and a final draw at 32.
            # Slot 30 aliases it for 32 draws before switching to inline bytes.
            requested = 128 * (8192 - 16) + (8192 - 32) + 32 * 8192
            self.assertIn(f"stage requested={requested} uploaded=8192 status=0".encode(), result.stderr)
            self.assertIn(b"sample upload 2048x2048 levels=2 bytes=20971520 success=1", result.stderr)
            self.assertEqual(result.stderr.count(b"sample upload 2x2 levels=2 bytes=20 success=1"), 2)
            # The guest checks precompiled, specialized, sampled and resident readbacks.
            self.assertIn(b"iUWPGPU nextDrawable 37.0x19.0 format=80", result.stderr)
            self.assertIn(b"mig=24 ", result.stderr)
            self.assertIn(b"iUWPGPU present 37x19 resident=1 status=0", result.stderr)
            self.assertIn(b"mig=23 ", result.stderr)
            self.assertIn(b"iUWPGPU commit encoders=2 drawable=0 status=4", result.stderr)
            with Image.open(capture, formats=["BMP"]) as image:
                self.assertEqual(image.size, (37, 19))
                # Earlier offscreen passes were solid red and solid cyan.
                expected = Image.new("RGB", image.size, (255, 0, 0))
                expected.paste((0, 255, 255), (3, 5, 10, 9))
                self.assertEqual(image.tobytes(), expected.tobytes())
            grouped = root / "grouped.bmp"
            grouped_result = launch("metalpass", 0, frame=grouped, extra=(
                "--guest-env", "IUWP_COMPRESSED_TEXTURES=1",
                "--guest-env", "IUWP_BATCH_PASSES=1", "--wait-frames", "1"))
            self.assertIn(b"Sparse texture bind, nil and rebind passed", grouped_result.stdout)
            self.assertNotIn(b"iUWPGPU execution failed", grouped_result.stderr)
            with Image.open(grouped, formats=["BMP"]) as image:
                self.assertEqual(image.size, expected.size)
                self.assertEqual(image.tobytes(), expected.tobytes())
            # Application Mode pipelines drawables. Its default must probe
            # the bridge, while an explicit opt-out keeps immediate passes.
            for enabled in (True, False):
                with self.subTest(auto_groups=enabled):
                    flags = ["--guest-env", "IUWP_PIPELINED=1"]
                    if not enabled:
                        flags.extend(["--guest-env", "IUWP_BATCH_PASSES=0"])
                    output = root / f"pipeline-{int(enabled)}.bmp"
                    trial = launch("metalpass", 0, frame=output,
                                   extra=(*flags, "--wait-frames", "1"))
                    self.assertIn(f"iUWPGPU pass groups={int(enabled)}".encode(), trial.stderr)
                    self.assertNotIn(b"iUWPGPU execution failed", trial.stderr)
                    with Image.open(output, formats=["BMP"]) as image:
                        self.assertEqual(image.size, expected.size)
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


def benchmark_drawable(args):
    """Compare complete guest commits with host paints, excluding cold launch."""
    from unittest.mock import patch
    from lifecycle import desktop_window

    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        app, home = root / "App", root / "home"
        app.mkdir()
        home.mkdir()
        shutil.copyfile(BUILD / "metalpass", app / "metalpass")
        command = [args.host.resolve(), "--sysroot", args.sysroot.resolve(), "--home", home,
                   "--bundle-id", "org.iuwp.metal", "--uikit-runtime", args.runtime.resolve(),
                   "--display", "390x844", "--window", "--trace", "--guest-env",
                   "IUWP_BENCH_DRAWABLE=1", app / "metalpass"]
        if args.pipelined:
            command[-1:-1] = ["--guest-env", "IUWP_PIPELINED=1"]
        with patch.dict(os.environ, WSM_REIMS_DLL=str(args.dll.resolve(strict=True))):
            with desktop_window(command, root) as window:
                trace = bytearray()

                def finished():
                    trace.extend(window.trace.read())
                    return b"Metal frames=" in trace and b"exit[1]" in trace[-4096:]

                window.wait(finished, "Metal guest completion", timeout=60)
                window.close()
        _, start, body = trace.partition(b"Metal start")
        result = re.search(rb"Metal frames=(\d+) elapsed_ns=(\d+)", body)
        if not start or not result or b"resident=1 status=0" not in trace:
            raise AssertionError(f"Missing resident Metal timing. Trace tail {trace[-900:]!r}")
        frames, elapsed = map(int, result.groups())
        interval = body[:result.start()]
        paints = interval.count(b"desktop paint ")
        shared = interval.count(b"backend=d3d12 upload=0")
        if not paints or not elapsed:
            raise AssertionError("missing window paints or elapsed time")
        seconds = elapsed / 1e9
        print(f"frames={frames} paints={paints} elapsed_ns={elapsed} "
              f"d3d12_paints={shared} guest_fps={frames / seconds:.2f} paints_per_second={paints / seconds:.2f}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sysroot", type=Path)
    parser.add_argument("dll", type=Path)
    parser.add_argument("--host", type=Path, default=HOST)
    parser.add_argument("--drawable-benchmark", action="store_true")
    parser.add_argument("--pipelined", action="store_true", help="Queue application drawable benchmark submissions")
    parser.add_argument("--runtime", type=Path, default=BUILD / "Runtime")
    args, rest = parser.parse_known_args()
    if args.pipelined and not args.drawable_benchmark:
        parser.error("--pipelined requires --drawable-benchmark")
    if args.drawable_benchmark:
        if rest:
            parser.error(f"unexpected benchmark arguments: {rest}")
        benchmark_drawable(args)
        raise SystemExit
    unittest.main(argv=[__file__, *rest])
