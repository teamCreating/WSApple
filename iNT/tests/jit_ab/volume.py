"""Clone a stopped test-only 24C69 volume, preserving links and rebinding live owner records."""
import ctypes
import os
from pathlib import Path
import struct
import zlib


def clone(source: Path, target: Path):
    meta = ".iuwp-boot-memory.bin"
    raw = bytearray((source / meta).read_bytes())
    def check(condition):
        if not condition:
            raise ValueError("Unexpected volume metadata or reparse point")
    check(zlib.crc32(raw[64:]) == struct.unpack_from("<I", raw, 20)[0])
    check(int.from_bytes(raw[32:48], "little") == source.stat().st_ino)
    check(not target.exists() and not target.is_relative_to(source))
    target.mkdir()
    check(source.stat().st_dev == target.stat().st_dev)
    raw[32:48] = target.stat().st_ino.to_bytes(16, "little")
    ids = {}
    off = 64
    count = struct.unpack_from("<I", raw, 52)[0]
    for _ in range(count):
        ident = int.from_bytes(raw[off+8:off+24], "little")
        birth = struct.unpack_from("<Q", raw, off + 24)[0]
        ids[ident, birth] = off
        flags = raw[off+42]
        off += 44 + 12 * bool(flags & 2)
        for flag in (8, 16):
            if flags & flag:
                off += 1 + raw[off]
    copy_file = ctypes.WinDLL("kernel32", use_last_error=True).CopyFileW
    copy_file.argtypes = [ctypes.c_wchar_p, ctypes.c_wchar_p, ctypes.c_int]
    links = {}

    def longpath(path):
        return "\\\\?\\" + str(path)

    def created(st):
        return st.st_birthtime_ns // 100 + 116444736000000000

    def copy(a, b):
        st = os.stat(longpath(a), follow_symlinks=False)
        check(not st.st_file_attributes & 1024)
        if os.path.isdir(longpath(a)):
            if a != source:
                os.mkdir(longpath(b))
            with os.scandir(longpath(a)) as items:
                for item in items:
                    if a != source or item.name != meta:
                        copy(a/item.name, b/item.name)
            os.utime(longpath(b), ns=(st.st_atime_ns, st.st_mtime_ns))
        elif st.st_ino in links:
            os.link(links[st.st_ino], longpath(b))
        else:
            if not copy_file(longpath(a), longpath(b), 1):
                raise ctypes.WinError(ctypes.get_last_error())
            if st.st_nlink > 1:
                links[st.st_ino] = longpath(b)
        pos = ids.pop((st.st_ino, created(st)), None)
        if pos is not None:
            dest = os.stat(longpath(b))
            raw[pos+8:pos+24] = dest.st_ino.to_bytes(16, "little")
            struct.pack_into("<Q", raw, pos+24, created(dest))

    copy(source, target)
    struct.pack_into("<I", raw, 20, zlib.crc32(raw[64:]))
    (target/meta).write_bytes(raw)
    return count - len(ids)
