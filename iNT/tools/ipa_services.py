"""Discover application capabilities without treating bundle metadata as host launch arguments."""
from dataclasses import dataclass, field
import mmap
from pathlib import Path
import plistlib
import re
import stat
import struct

# These limits match the ARM64 installer and the WSM catalog protocol.
MAX_IMAGE = 256 << 20
MAX_SERVICES = 16
MAX_PLIST = 16 << 20
MAX_FRAMEWORKS = 256
ARM64 = 0x0100000c
MH_MAGIC_64 = 0xfeedfacf
LC_SYMTAB = 2
LC_LOADS = {0xc, 0x80000018, 0x8000001f, 0x20, 0x80000023}
IMPORTS = {
    b"_OBJC_CLASS_$_UIPasteboard": "pasteboard",
    b"_MTLCreateSystemDefaultDevice": "metal",
    b"_OBJC_CLASS_$_CAMetalLayer": "metal",
    b"_SecTrustEvaluate": "trust",
    b"_SecTrustEvaluateWithError": "trust",
    b"_SecItemCopyMatching": "keychain",
    b"_notify_register_check": "notifications",
    b"_notify_register_plain": "notifications",
    b"_notify_post": "notifications",
    b"_notify_register_dispatch": "notifications",
    b"_notify_register_mach_port": "notifications",
}
FRAMEWORKS = {
    "CoreML": "coreml",
    "Metal": "metal", "MetalKit": "metal", "Security": "security",
    "UserNotifications": "notifications",
}


@dataclass
class Requirements:
    capabilities: set[str] = field(default_factory=set)
    workers: dict[str, Path] = field(default_factory=dict)


def _slice(data):
    if len(data) < 32 or len(data) > MAX_IMAGE:
        return None
    if struct.unpack_from(">I", data)[0] != 0xcafebabe:
        return 0, len(data)
    count = struct.unpack_from(">I", data, 4)[0]
    if count > 4096 or 8 + 20 * count > len(data):
        return None
    candidates = []
    for i in range(count):
        cpu, subtype, start, size, _ = struct.unpack_from(">5I", data, 8 + i * 20)
        if cpu == ARM64 and start >= 8 + 20 * count and size >= 32 and start + size <= len(data):
            candidates.append((subtype & 0xffffff, start, size))
    return min(candidates)[1:] if candidates else None


def imports(data):
    """Read linked libraries and actual undefined nlist symbols, never arbitrary IPA strings."""
    selected = _slice(data)
    if not selected:
        return set()
    base, size = selected
    magic, cpu, _, _, count, span = struct.unpack_from("<6I", data, base)
    if (magic, cpu) != (MH_MAGIC_64, ARM64) or span > size - 32 or count > min(65536, span // 8):
        return set()
    result = set()
    pos = base + 32
    end = pos + span
    symbols = None
    for _ in range(count):
        if pos + 8 > end:
            return set()
        cmd, length = struct.unpack_from("<II", data, pos)
        if length < 8 or pos + length > end:
            return set()
        if cmd in LC_LOADS and length >= 24:
            name = struct.unpack_from("<I", data, pos + 8)[0]
            if 24 <= name < length:
                path = data[pos + name:pos + min(length, name + 1024)].split(b"\0", 1)[0]
                leaf = path.rsplit(b"/", 1)[-1].decode("utf-8", "replace")
                if leaf in FRAMEWORKS:
                    result.add(FRAMEWORKS[leaf])
        if cmd == LC_SYMTAB and length >= 24:
            symbols = struct.unpack_from("<4I", data, pos + 8)
        pos += length
    if symbols:
        table, count, strings, length = symbols
        if table + count * 16 <= size and strings + length <= size:
            width = max(map(len, IMPORTS)) + 1
            for i in range(min(count, 1 << 20)):
                name, kind = struct.unpack_from("<IB", data, base + table + i * 16)
                if kind != 1 or name >= length:  # N_UNDF | N_EXT
                    continue
                start = base + strings + name
                key, term, _ = data[start:start + min(width, length - name)].partition(b"\0")
                if term and key in IMPORTS:
                    result.add(IMPORTS[key])
    return result


def _children(folder, checked, limit):
    try:
        mode = checked(folder).st_mode
    except FileNotFoundError:
        return []
    if not stat.S_ISDIR(mode):
        raise ValueError(f"expected bundle directory at {folder.name}")
    items = []
    for entry in folder.iterdir():
        if len(items) == limit:
            raise ValueError(f"too many entries in {folder.name}")
        items.append(entry)
    return sorted(items)


def _plist(path, checked):
    entry = checked(path)
    if not stat.S_ISREG(entry.st_mode) or entry.st_size > MAX_PLIST:
        raise ValueError(f"invalid service property list at {path.name}")
    value = plistlib.loads(path.read_bytes())
    if not isinstance(value, dict):
        raise ValueError(f"invalid service dictionary at {path.name}")
    return value


def discover(folder, executable, checked, component, check_slice):
    plan = Requirements()
    # Also inspect dynamically loaded frameworks, e.g. an engine with its own Metal imports.
    images = [folder / executable]
    for entry in _children(folder / "Frameworks", checked, MAX_FRAMEWORKS):
        if entry.suffix == ".framework" and stat.S_ISDIR(checked(entry).st_mode):
            images.append(entry / component(entry.stem))
        elif entry.suffix == ".dylib":
            images.append(entry)
    for image in images:
        try:
            info = checked(image)
        except FileNotFoundError:
            continue
        if stat.S_ISREG(info.st_mode) and 32 <= info.st_size <= MAX_IMAGE:
            with image.open("rb") as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
                plan.capabilities.update(imports(data))

    plan.workers = private_workers(folder, checked, component, check_slice)
    return plan


def private_workers(folder, checked, component, check_slice):
    workers = {}
    for entry in _children(folder / "XPCServices", checked, MAX_SERVICES + 1):
        if entry.suffix != ".xpc" or not stat.S_ISDIR(checked(entry).st_mode):
            continue
        info = _plist(entry / "Info.plist", checked)
        spec = info.get("XPCService", {})
        if (info.get("CFBundlePackageType") != "XPC!" or not isinstance(spec, dict)
                or spec.get("ServiceType", "Application") != "Application"):
            continue
        name = info.get("CFBundleIdentifier")
        # The only exported name is the private bundle identifier. Never accept
        # a system name, a host alias, a launchd job or arguments from a guest.
        if (not isinstance(name, str) or not re.fullmatch(r"[a-zA-Z0-9._-]{1,127}", name)
                or any(name == prefix or name.startswith(prefix + ".") for prefix in ("com.apple", "org.iuwp"))
                or name in workers):
            raise ValueError(f"invalid or duplicate private XPC service at {entry.name}")
        program = entry / component(info.get("CFBundleExecutable"))
        meta = checked(program)
        if not stat.S_ISREG(meta.st_mode) or not 32 <= meta.st_size <= MAX_IMAGE:
            raise ValueError(f"invalid XPC executable at {entry.name}")
        with program.open("rb") as stream:
            magic, cpu, _, kind = struct.unpack("<4I", stream.read(16))
            if (magic, cpu, kind) != (MH_MAGIC_64, ARM64, 2):
                raise ValueError(f"expected a thin ARM64 XPC executable at {entry.name}")
            try:
                check_slice(stream, 0, meta.st_size)
            except SystemExit as error:
                raise ValueError(f"invalid or encrypted XPC executable at {entry.name}") from error
        if len(workers) == MAX_SERVICES:
            raise ValueError("too many private XPC services")
        workers[name] = program
    return workers


def firmware_identity(root, checked):
    """Match sparse system directories by build and the primary dyld cache UUID."""
    def file(relative):
        path = root / relative
        for parent in reversed(path.relative_to(root).parents):
            checked(root / parent)
        if not stat.S_ISREG(checked(path).st_mode):
            raise ValueError("invalid firmware file")
        return path

    version = file("System/Library/CoreServices/SystemVersion.plist")
    build = _plist(version, checked).get("ProductBuildVersion")
    if not isinstance(build, str) or not build:
        raise ValueError("missing iOS build version")
    for prefix in ("System/Cryptexes/OS/", ""):
        try:
            cache = file(prefix + "System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e")
        except FileNotFoundError:
            continue
        with cache.open("rb") as stream:
            header = stream.read(104)
        if len(header) != 104 or not header.startswith(b"dyld_v1") or not any(header[88:]):
            raise ValueError("invalid dyld cache identity")
        return build, header[88:]
    raise FileNotFoundError("missing primary dyld cache")


def notification_program(sysroot, checked, *, required=True):
    """Resolve only the supported original listener from the trusted system inventory."""
    public = "com.apple.system.notification_center"
    path = sysroot / "System/Library/xpc/launchd.plist"
    for parent in reversed(path.relative_to(sysroot).parents):
        checked(sysroot / parent)
    jobs = _plist(path, checked).get("LaunchDaemons")
    if not isinstance(jobs, dict):
        raise ValueError("missing LaunchDaemons inventory")
    matches = [job for job in jobs.values() if isinstance(job, dict)
               and isinstance(job.get("MachServices"), dict) and public in job["MachServices"]]
    if len(matches) != 1:
        if not required:
            return None
        raise ValueError("expected one original notification service")
    job = matches[0]
    argv = job.get("ProgramArguments")
    program = job.get("Program") or (argv[0] if isinstance(argv, list) and argv else None)
    if job.get("Disabled") or job["MachServices"][public] is False or program != "/usr/sbin/notifyd":
        if not required:
            return None
        raise ValueError("disabled or unsupported original notification service")
    path = sysroot / program.lstrip("/")
    for parent in reversed(path.relative_to(sysroot).parents):
        checked(sysroot / parent)
    if not stat.S_ISREG(checked(path).st_mode):
        raise ValueError("missing original notification worker")
    return path
