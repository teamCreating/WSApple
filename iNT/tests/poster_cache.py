# SPDX-License-Identifier: GPL-3.0-or-later
"""Pre-launch maintenance for an offline iDroid /var, following iDroid's PosterCache.java."""
from hashlib import file_digest
import os
from pathlib import Path
import stat


GPU_MODES = ("full", "apps", "services")
EXTENSIONS = Path("mobile/Library/Application Support/PRBPosterExtensionDataStore/61/Extensions")
MERCURY = "com.apple.MercuryPoster"
COLLECTIONS = "com.apple.WallpaperKit.CollectionsPoster"
GENERATED = ("descriptors", "staticdescriptors", "configurations")
BUNDLES = Path("PosterSnapshotCache.bundle/SnapshotBundles")
COMPOSITE = Path("Snapshot.pks/Resources/Composite.atx")
TEXTURE = b"AAPL\r\n\x1a\n"
CLEAR = bytes.fromhex("fcfdffffffffffff0000000000000000")
EMPTY_BATCH = CLEAR * 512
EMPTY_BLOCKS = (CLEAR, bytes(16))
BLOCKS = 16384

# iNT round 246. Opaque black is a valid colour. Only retire the exact
# Mercury artifact and the matching generated preview, once per version.
BAD_HOME = "RuntimeSnapshot-375002f711605c15e31c01b1546256f16678a324e6d8ed6c12a74d281ca0147a-home.atx"
BAD_SIZE = 2_998_280
BAD_SHA256 = "56e23aaaba0f51850ca2bf248bc4e2fbb08eafcc21823d3fdcacbefcad4507aa"


def _plain(path, *, file=False):
    try:
        info = path.lstat()
    except (FileNotFoundError, NotADirectoryError):
        return False
    if getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
        return False
    if file:
        return stat.S_ISREG(info.st_mode) and info.st_nlink == 1
    return stat.S_ISDIR(info.st_mode)


def _directories(base, relative):
    # Check even the fixed path components before traversing them. On
    # Windows a directory junction need not be a symbolic link.
    for part in Path(relative).parts:
        base /= part
        if not _plain(base):
            return
    for child in sorted(base.iterdir()):
        if _plain(child):
            yield child


def _known_black(image):
    if image.stat().st_size != BAD_SIZE:
        return False
    with image.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest() == BAD_SHA256


def _empty(stream):
    # iDroid's first ASTC block must be transparent black. Thereafter
    # zero padding is allowed. An incomplete final block is ignored.
    if stream.read(8) != TEXTURE:
        return False
    stream.seek(BLOCKS)
    if stream.read(16) != CLEAR:
        return False
    while chunk := stream.read(len(EMPTY_BATCH)):
        if chunk == EMPTY_BATCH:
            continue
        for i in range(0, len(chunk) - 15, 16):
            if chunk[i:i + 16] not in EMPTY_BLOCKS:
                return False
    return True


def _cache_reason(cache, mercury, png):
    check_empty = not png and not os.path.lexists(cache.with_name("SnapshotCache.empty"))
    check_black = mercury and not png and not os.path.lexists(cache.with_name("SnapshotCache.black-246"))
    if not (png or check_empty or check_black):
        return None
    for bundle in _directories(cache, BUNDLES):
        image = bundle / COMPOSITE
        if not (_plain(bundle / "Snapshot.pks") and _plain(image.parent) and _plain(image, file=True)):
            continue
        if png or check_empty:
            with image.open("rb") as stream:
                # ImageIO may have written PNG despite the .atx name.
                if png and stream.read(4) == b"AAPL":
                    return "before-png"
                if check_empty and _empty(stream):
                    return "empty"
        if check_black and _known_black(image):
            return "black-246"
    return None


def _save(data, source, name, reason, moved):
    destination = source.with_name(name)
    # A downgrade can regenerate ATX. Retain every previous migration.
    number = 2
    while os.path.lexists(destination):
        if reason != "before-png":
            return
        destination = source.with_name(f"{name}-{number}")
        number += 1
    source.rename(destination)
    moved.append({"reason": reason, "source": source.relative_to(data).as_posix(),
                  "backup": destination.relative_to(data).as_posix()})


def _refresh_version(data, version, mercury, png, kind, moved):
    if mercury and kind == "configurations":
        home = version / BAD_HOME
        saved = BAD_HOME + ".black-246"
        if not os.path.lexists(version / saved) and _plain(home, file=True) and _known_black(home):
            _save(data, home, saved, "black-246", moved)
    scratch = version / "scratch"
    cache = scratch / "SnapshotCache.cachedb"
    if _plain(scratch) and _plain(cache):
        reason = _cache_reason(cache, mercury, png)
        if reason:
            _save(data, cache, "SnapshotCache." + reason, reason, moved)


def refresh(data, gpu_mode, *, cpu_compositor=False):
    """Run under the data-volume lock. Failed maintenance is nonfatal, as on iDroid."""
    if gpu_mode not in GPU_MODES:
        raise ValueError("invalid GPU mode")
    png = cpu_compositor or gpu_mode in ("apps", "services")
    report = {"policy": "before-png" if png else "empty", "moved": [], "warnings": []}
    try:
        if _plain(data):
            for provider in _directories(data, EXTENSIONS):
                if png and provider.name not in (MERCURY, COLLECTIONS):
                    continue
                for kind in GENERATED:
                    for item in _directories(provider, kind):
                        for version in _directories(item, "versions"):
                            _refresh_version(data, version, provider.name == MERCURY, png, kind, report["moved"])
    except OSError as error:
        report["warnings"].append(str(error))
    return report
