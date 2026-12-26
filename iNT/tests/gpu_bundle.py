"""Build and package the iOS system-mode iUWPGPU.bundle plug-in."""
import argparse
from hashlib import sha256
import plistlib
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

from ld64 import ROOT, linker

BUILD = ROOT / "build"
ZIG = ROOT / ".venv/Lib/site-packages/ziglang/zig.exe"


def objc_fixups(image, segments, sections, fixups):
    # Darwin LLD only emits DYLD_CHAINED_PTR_64. Use the arm64e userland
    # format so dyld authenticates class pointers and IMPs in the guest.
    def target(slot):
        raw, = struct.unpack_from("<Q", image, slot)
        if raw >> 63:
            raise ValueError("expected local Objective-C metadata")
        return raw & ((1 << 36) - 1)

    auth = {}
    # Each 64-bit CFConstantString starts with the same authenticated isa
    # as a class object. CoreFoundation checks it even for a property key.
    strings, size = sections.get(b"__cfstring", (0, 0))
    if size % 32:
        raise ValueError("unexpected constant string size")
    for slot in range(strings, strings + size, 32):
        auth[slot] = (2, 0x6AE1)
    data, length = sections[b"__objc_data"]
    if length % 40:
        raise ValueError("unexpected Objective-C class size")
    for cls in range(data, data + length, 40):
        # __ptrauth_objc_isa_pointer and __ptrauth_objc_super_pointer.
        auth[cls] = (2, 0x6AE1)
        auth[cls + 8] = (2, 0xB5AB)
        auth[cls + 32] = (2, 0x61F8)  # __ptrauth_objc_class_ro
        ro = target(cls + 32)
        methods = target(ro + 32)
        if methods:
            auth[ro + 32] = (2, 0xC310)  # __ptrauth_objc_method_list_pointer
            stride, count = struct.unpack_from("<II", image, methods)
            if stride & 0x80000000 and (stride & 0xFFFF) == 12:
                continue  # Relative entries have no absolute IMP fixup.
            if stride != 24 or count > len(image) // stride:
                raise ValueError(f"unexpected method layout {stride:#x} at {methods:#x}")
            for index in range(count):
                auth[methods + 8 + index * stride + 16] = (0, 0)

    starts = fixups + struct.unpack_from("<I", image, fixups + 4)[0]
    for index, base in enumerate(segments):
        record, = struct.unpack_from("<I", image, starts + 4 + index * 4)
        if not record:
            continue
        at = starts + record
        page, fmt, offset, _, count = struct.unpack_from("<HHQIH", image, at + 4)
        if fmt != 2 or offset != base:
            raise ValueError("unsupported chained fixup segment")
        struct.pack_into("<H", image, at + 6, 12)  # DYLD_CHAINED_PTR_ARM64E_USERLAND24
        for p in range(count):
            delta, = struct.unpack_from("<H", image, at + 22 + p * 2)
            if delta == 0xFFFF:
                continue
            while True:
                if delta % 8 or delta + 8 > page:
                    raise ValueError("invalid arm64e chain offset")
                slot = base + p * page + delta
                raw, = struct.unpack_from("<Q", image, slot)
                bind, step = raw >> 63, ((raw >> 51) & 0xFFF) * 4
                value = raw & ((1 << 51) - 1)
                if value >= (1 << (24 if bind else 32)) or step % 8:
                    raise ValueError("unsupported Metal plug-in relocation")
                value |= (bind << 62) | ((step // 8) << 51)
                if slot in auth:
                    key, discriminator = auth.pop(slot)
                    value |= (1 << 63) | (key << 49) | (1 << 48) | (discriminator << 32)
                struct.pack_into("<Q", image, slot, value)
                if not step:
                    break
                delta += step
    if auth:
        raise ValueError("missing Objective-C fixups")


def finish_arm64e(binary, file_type):
    # LLD drops the subtype (see arm64e_threads.py); sign the final image.
    image = bytearray(binary.read_bytes())
    magic, cpu, subtype, kind, count = struct.unpack_from("<5I", image)
    if (magic, cpu, kind) != (0xFEEDFACF, 0x0100000C, file_type) or subtype not in (0, 2, 0x80000002):
        raise ValueError("unexpected Metal bundle format")
    at, segments, sections, fixups, start = 32, [], {}, None, None
    for _ in range(count):
        cmd, size = struct.unpack_from("<II", image, at)
        if cmd == 0x19:
            segments.append(struct.unpack_from("<Q", image, at + 40)[0])
            for pos in range(at + 72, at + size, 80):
                name, _, address, length = struct.unpack_from("<16s16sQQ", image, pos)
                sections[name.rstrip(b"\0")] = address, length
        elif cmd == 0x80000034:
            fixups, = struct.unpack_from("<I", image, at + 8)
        elif cmd == 0x1D:
            start, = struct.unpack_from("<I", image, at + 8)
        at += size
    if not start or not fixups:
        raise ValueError("missing signature or chained fixups")
    if file_type == 8:
        objc_fixups(image, segments, sections, fixups)
    tag, length, entries, slot, offset = struct.unpack_from(">5I", image, start)
    cd = start + offset
    hashes, _, special, pages, limit = struct.unpack_from(">5I", image, cd + 16)
    page = 1 << image[cd + 39]
    if ((tag, entries, slot) != (0xFADE0CC0, 1, 0) or image[cd:cd + 4] != bytes.fromhex("fade0c02") or
            image[cd + 36:cd + 38] != bytes((32, 2)) or special or limit != start or
            pages != (limit + page - 1) // page or offset + hashes + pages * 32 > length):
        raise ValueError("unexpected LLD ad-hoc signature")
    struct.pack_into("<I", image, 8, 0x80000002)
    for n in range(pages):
        digest = cd + hashes + n * 32
        image[digest:digest + 32] = sha256(image[n * page:min((n + 1) * page, limit)]).digest()
    binary.write_bytes(image)


def build_metal(*, output_directory=BUILD / "Runtime" / "System", zig=ZIG, darwin_linker=None, probe=False):
    name = "iUWPGPU"
    folder = output_directory.resolve() / (name + ".bundle")
    folder.mkdir(exist_ok=True, parents=True)
    inputs = sorted((ROOT / "tests/gpu").glob("*.tbd"))
    link = [str(darwin_linker), "-flavor", "darwin"] if darwin_linker else linker()
    with tempfile.TemporaryDirectory(dir=folder) as tmp:
        binary = Path(tmp) / name

        def compile_unit(unit):
            obj = Path(tmp) / (Path(unit).stem + ".o")
            subprocess.run([str(zig), "clang", "-target", "arm64e-apple-ios17.0",
                            "-fptrauth-calls", "-fptrauth-returns", "-fptrauth-intrinsics",
                            "-isystem", Path(zig).parent / "lib/include", "-ffreestanding",
                            "-fblocks", "-mno-red-zone", "-fno-stack-protector", "-O2",
                            "-Wall", "-Wextra", "-Werror", "-DIUWP_SYSTEM_GPU=1",
                            "-c", unit, "-o", obj], cwd=ROOT, check=True)
            if struct.unpack_from("<III", obj.read_bytes()) != (0xFEEDFACF, 0x0100000C, 2):
                raise ValueError("Metal system plug-in requires arm64e objects")
            return obj

        objects = [compile_unit(unit) for unit in ("src/guest/metal.m", "src/guest/present.c")]
        subprocess.run([*link, "-arch", "arm64", "-platform_version", "ios", "17.0", "17.0",
                        "-bundle", "-fixup_chains", "-adhoc_codesign", "-o", binary,
                        *objects, *inputs], cwd=ROOT, check=True)
        finish_arm64e(binary, 8)
        binary.replace(folder / name)
        if probe:
            test = Path(tmp) / "gpu-load"
            subprocess.run([*link, "-arch", "arm64", "-platform_version", "ios", "17.0", "17.0",
                            "-fixup_chains", "-adhoc_codesign", "-e", "_main", "-o", test,
                            compile_unit("tests/gpu/load.c"), ROOT / "tests/gpu/libSystem.tbd",
                            ROOT / "tests/gpu/objc.tbd", ROOT / "tests/gpu/CoreFoundation.tbd"],
                           cwd=ROOT, check=True)
            finish_arm64e(test, 2)
            test.replace(folder.parent / test.name)
    info = dict(CFBundleExecutable=name, CFBundleIdentifier="org.iuwp.gpu", CFBundleName=name,
                CFBundlePackageType="BNDL", CFBundleSupportedPlatforms=["iPhoneOS"],
                **{"CFBundleVersion": "1"}, NSPrincipalClass="IUWPGPUDevice")
    (folder / "Info.plist").write_bytes(plistlib.dumps(info))
    print(f"Built {folder / name}")
    return folder


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-directory", type=Path, default=BUILD / "Runtime" / "System")
    parser.add_argument("--zig", type=Path, default=ZIG)
    parser.add_argument("--rust-lld", type=Path)
    parser.add_argument("--probe", action="store_true")
    parser.add_argument("--sysroot", type=Path)
    parser.add_argument("--host", type=Path, default=BUILD / "iuwp.exe")
    options = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        app = Path(tmp) / "App"
        bundle = build_metal(output_directory=app if options.sysroot else options.output_directory,
                             zig=options.zig.resolve(), probe=options.probe or bool(options.sysroot),
                             darwin_linker=options.rust_lld.resolve() if options.rust_lld else None)
        if options.sysroot:
            home = Path(tmp) / "Home"
            home.mkdir()
            subprocess.run([options.host.resolve(), "--sysroot", options.sysroot.resolve(), "--home", home,
                            app / "gpu-load"], check=True, timeout=30)
            shutil.copytree(bundle, options.output_directory / bundle.name, dirs_exist_ok=True)
