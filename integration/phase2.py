"""Run identical universal Mach-O files and VM operations on both real hosts."""
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import tempfile

from darwin import EXIT_STATUS, MESSAGE, executable


ROOT = Path(__file__).resolve().parents[1]
ZIG = ROOT / "iNT/.venv/Lib/site-packages/ziglang/zig.exe"
PAGE = 16384
MARKERS = {0: b"CPU:   arm64\n", 2: b"CPU:  arm64e\n"}


def universal(wide):
    """Reverse the order for fat64 so a first- or last-entry shortcut fails."""
    output = bytearray(3 * PAGE)
    struct.pack_into(">II", output, 0, 0xCAFEBABF if wide else 0xCAFEBABE, 2)
    for index, subtype in enumerate((2, 0) if wide else (0, 2)):
        image = bytearray(executable())
        if not image.endswith(MESSAGE) or len(MARKERS[subtype]) != len(MESSAGE):
            raise ValueError("unexpected reference Mach-O layout")
        image[-len(MESSAGE):] = MARKERS[subtype]
        struct.pack_into("<I", image, 8, subtype)
        offset = PAGE * (1 + index)
        if wide:
            struct.pack_into(">IIQQII", output, 8 + 32 * index, 0x100000C, subtype,
                             offset, len(image), 14, 0)
        else:
            struct.pack_into(">IIIII", output, 8 + 20 * index, 0x100000C, subtype,
                             offset, len(image), 14)
        output[offset:offset + len(image)] = image
    return output


def memory_image(directory):
    obj = directory / "vm.o"
    code = directory / "vm.bin"
    subprocess.run([ZIG, "cc", "-target", "aarch64-freestanding", "-c",
                    ROOT / "integration/phase2.s", "-o", obj], check=True)
    subprocess.run([ZIG, "objcopy", "-O", "binary", "-j", ".text", obj, code], check=True)
    # Keep LC_MAIN and the RX header of the reference image. The assembly
    # contains only local branches, with no link-time fixups or external data.
    template = executable()
    entry, = struct.unpack_from("<Q", template, 32 + 72 + 8)
    image = bytearray(template[:entry] + code.read_bytes())
    struct.pack_into("<Q", image, 32 + 48, len(image))
    return image


def main():
    env = {k: v for k, v in os.environ.items()
           if not k.upper().startswith(("WSM_", "IUWP_", "DYLD_"))}
    with tempfile.TemporaryDirectory(prefix="wsapple-phase2-") as folder:
        runtime = Path(folder)
        (runtime / "cache").mkdir()
        binaries = runtime / "rootfs/bin"
        binaries.mkdir(parents=True)
        bad_fat = universal(True)
        struct.pack_into(">Q", bad_fat, 8 + 32 + 8, (1 << 64) - PAGE)
        bad_segment = bytearray(executable())
        struct.pack_into("<Q", bad_segment, 32 + 48, len(bad_segment) + 1)
        for name, payload, errors in [
            ("fat32", universal(False), None),
            ("fat64", universal(True), None),
            ("bad-table", bad_fat, (b"invalid universal binary", b"invalid Mach-O architecture table")),
            ("bad-segment", bad_segment, (b"invalid segment range",) * 2),
            ("vm", memory_image(runtime), None),
        ]:
            file = binaries / name
            file.write_bytes(payload)
            print(name, "sha256", hashlib.sha256(payload).hexdigest(), flush=True)
            for index, (host, cmd) in enumerate([
                ("iNT", [ROOT / "iNT/build/iuwp.exe", file]),
                ("WSM", [ROOT / "wsm/target/release/wsm.exe", "run", "--runtime", runtime,
                         "--", f"/bin/{name}"]),
            ]):
                p = subprocess.run(cmd, cwd=runtime, env=env, stdin=subprocess.DEVNULL,
                                   capture_output=True, timeout=30)
                print(f"  {host} exit={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}", flush=True)
                if errors:
                    ok = p.returncode == (125, 1)[index] and not p.stdout and errors[index] in p.stderr
                else:
                    expected = (51, b"") if name == "vm" else (EXIT_STATUS, MARKERS[index * 2])
                    ok = (p.returncode, p.stdout) == expected and not p.stderr
                if not ok:
                    raise SystemExit(f"{name} failed on {host}")


if __name__ == "__main__":
    main()
