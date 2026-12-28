# SPDX-License-Identifier: GPL-3.0-or-later
"""Crash-safe Windows-to-System-Mode IPA install/uninstall queue and state manager.

All state is scoped strictly to the target environment's ``--system-data`` volume
under ``<system-data>/iUWP/ipa-queue/``. Standalone app library records under
``%LOCALAPPDATA%\\iUWP\\Apps`` are never treated as System Mode credentials.
"""

from __future__ import annotations

import argparse
from contextlib import contextmanager, redirect_stderr
from datetime import datetime, timezone
import hashlib
import io
import json
import os
from pathlib import Path
import re
import shutil
import stat
import struct
import sys
import tempfile
import time
import uuid
import zipfile
import zlib

# Allow running both as ``python iNT/tools/system_ipa.py`` and ``from tools import system_ipa``.
_TOOLS_DIR = Path(__file__).resolve().parent
if str(_TOOLS_DIR.parent) not in sys.path:
    sys.path.insert(0, str(_TOOLS_DIR.parent))
if __package__:
    from . import ipa
else:
    import ipa  # type: ignore[no-redef]

SCHEMA_VERSION = 1
QUEUE_RELATIVE = ("iUWP", "ipa-queue")
ENVIRONMENT_FILE = "environment.json"
QUEUE_FILE = "queue.json"
SESSION_FILE = "session.json"
QUEUE_LOCK_FILE = ".queue.lock"
STAGING_DIR = "staging"
MAX_QUEUE_BYTES = 16 << 20
MAX_ARCHIVE_MEMBERS = 16384
MAX_ENV_ID_LEN = 128
MAX_RECOVERY_ATTEMPTS = 3
LOCK_TIMEOUT_S = 5.0

BUNDLE_ID_RE = re.compile(r"^[a-zA-Z0-9.-]+$")
ENV_ID_RE = re.compile(r"^[a-zA-Z0-9][a-zA-Z0-9._:-]{0,127}$")
REQUEST_ID_RE = re.compile(r"^[0-9a-f]{16,64}$")
HEX_SHA256_RE = re.compile(r"^[0-9a-f]{64}$")

FAILURE_STAGES = ("preflight", "system-rejected", "registration", "icon-refresh")
INSTALL_STATES = ("pending-install", "installing", "installed", "failed", "cancelled")
UNINSTALL_STATES = ("pending-uninstall", "uninstalling", "uninstalled", "failed", "cancelled")
ACTIVE_STATES = ("pending-install", "installing", "pending-uninstall", "uninstalling")
IN_FLIGHT_STATES = ("installing", "uninstalling")
PENDING_STATES = ("pending-install", "pending-uninstall")


class SystemIpaError(ValueError):
    """Structured error carrying the protocol failure stage."""

    def __init__(self, message: str, *, stage: str = "system-rejected", code: int = 1):
        super().__init__(message)
        if stage not in FAILURE_STAGES:
            raise ValueError(f"invalid failure stage: {stage!r}")
        self.stage = stage
        self.code = code


class PreflightError(SystemIpaError):
    def __init__(self, message: str):
        super().__init__(message, stage="preflight")


class EnvironmentMismatchError(SystemIpaError):
    def __init__(self, message: str):
        super().__init__(message, stage="system-rejected")


def _utc_now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="milliseconds").replace("+00:00", "Z")


def _canonical_root(system_data: Path) -> str:
    return os.path.normcase(os.path.realpath(system_data))


def _validate_env_id(value: str) -> str:
    if not isinstance(value, str) or len(value) > MAX_ENV_ID_LEN or not ENV_ID_RE.fullmatch(value):
        raise SystemIpaError(f"invalid environment identifier: {value!r}", stage="preflight")
    return value


def _validate_bundle_id(value: str) -> str:
    if not isinstance(value, str) or len(value) > 255 or not BUNDLE_ID_RE.fullmatch(value) or ".." in value:
        raise PreflightError(f"invalid bundle identifier: {value!r}")
    return value


def _validate_request_id(value: str) -> str:
    if not isinstance(value, str) or not REQUEST_ID_RE.fullmatch(value):
        raise SystemIpaError(f"invalid request identifier: {value!r}", stage="preflight")
    return value


def queue_dir(system_data: Path) -> Path:
    return Path(os.path.abspath(system_data)).joinpath(*QUEUE_RELATIVE)


def volume_lock_path(system_data: Path) -> Path:
    """Match ``iNT/tests/phase5a.py::_volume_lock_path`` byte-for-byte."""
    normalized = _canonical_root(system_data)
    digest = hashlib.sha256(normalized.encode("utf-8", errors="surrogateescape")).hexdigest()[:24]
    return Path(tempfile.gettempdir()) / f"iuwp-data-lock-{digest}.lock"


def _lock_handle(handle, *, blocking: bool = False) -> bool:
    handle.seek(0)
    if os.name == "nt":
        import msvcrt

        mode = msvcrt.LK_LOCK if blocking else msvcrt.LK_NBLCK
        try:
            msvcrt.locking(handle.fileno(), mode, 1)
            return True
        except OSError:
            return False
    import fcntl

    flags = fcntl.LOCK_EX if blocking else (fcntl.LOCK_EX | fcntl.LOCK_NB)
    try:
        fcntl.flock(handle.fileno(), flags)
        return True
    except OSError:
        return False


def _unlock_handle(handle) -> None:
    try:
        handle.seek(0)
        if os.name == "nt":
            import msvcrt

            msvcrt.locking(handle.fileno(), msvcrt.LK_UNLCK, 1)
        else:
            import fcntl

            fcntl.flock(handle.fileno(), fcntl.LOCK_UN)
    except OSError:
        pass


def probe_volume_session_lock(system_data: Path) -> bool:
    """Return True iff another process currently holds the phase5a volume lock."""
    lock_path = volume_lock_path(system_data)
    if not lock_path.exists():
        return False
    try:
        with lock_path.open("r+b") as handle:
            handle.seek(0, os.SEEK_END)
            if handle.tell() == 0:
                return False
            if _lock_handle(handle, blocking=False):
                _unlock_handle(handle)
                return False
            return True
    except OSError:
        return True


def is_pid_alive(pid: int) -> bool:
    """Return True if ``pid`` refers to a currently running OS process."""
    if not isinstance(pid, int) or isinstance(pid, bool) or pid <= 0:
        return False
    if os.name == "nt":
        import ctypes
        from ctypes import wintypes

        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel.OpenProcess.argtypes = (wintypes.DWORD, wintypes.BOOL, wintypes.DWORD)
        kernel.OpenProcess.restype = wintypes.HANDLE
        kernel.GetExitCodeProcess.argtypes = (wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD))
        kernel.GetExitCodeProcess.restype = wintypes.BOOL
        kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
        process_query_limited = 0x1000
        still_active = 259
        handle = kernel.OpenProcess(process_query_limited, False, pid)
        if not handle:
            # ERROR_ACCESS_DENIED (5) means the process exists but we lack query access.
            return ctypes.get_last_error() == 5
        try:
            exit_code = wintypes.DWORD()
            if not kernel.GetExitCodeProcess(handle, ctypes.byref(exit_code)):
                return False
            return exit_code.value == still_active
        finally:
            kernel.CloseHandle(handle)
    try:
        os.kill(pid, 0)
        return True
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    except OSError:
        return False


def _checked_path(path: Path) -> os.stat_result:
    try:
        return ipa.checked(path)
    except ValueError as error:
        raise PreflightError(str(error)) from error


def _ensure_safe_dir(path: Path, *, create: bool = False) -> None:
    try:
        ipa.directory(path, create=create)
    except ValueError as error:
        raise PreflightError(str(error)) from error


def _check_system_data_tree(system_data: Path, *, create_queue: bool = False) -> Path:
    data = Path(os.path.abspath(system_data))
    try:
        ipa.check_library(data, create=False)
    except FileNotFoundError as error:
        raise SystemIpaError(f"system-data volume does not exist: {data}", stage="preflight") from error
    except ValueError as error:
        raise PreflightError(str(error)) from error
    if not data.is_dir():
        raise SystemIpaError(f"system-data path is not a directory: {data}", stage="preflight")
    root = queue_dir(data)
    if create_queue:
        _ensure_safe_dir(data / QUEUE_RELATIVE[0], create=True)
        _ensure_safe_dir(root, create=True)
        _ensure_safe_dir(root / STAGING_DIR, create=True)
    elif os.path.lexists(root):
        _ensure_safe_dir(data / QUEUE_RELATIVE[0], create=False)
        _ensure_safe_dir(root, create=False)
        staging = root / STAGING_DIR
        if os.path.lexists(staging):
            _ensure_safe_dir(staging, create=False)
    return root


def _atomic_write_json(target: Path, payload: dict) -> None:
    parent = target.parent
    _ensure_safe_dir(parent, create=False)
    raw = (json.dumps(payload, indent=2, sort_keys=True, ensure_ascii=True) + "\n").encode("utf-8")
    if len(raw) > MAX_QUEUE_BYTES:
        raise SystemIpaError(f"state file exceeds size limit: {target.name}", stage="system-rejected")
    tmp = parent / f".{target.name}.tmp-{uuid.uuid4().hex}"
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    try:
        with os.fdopen(fd, "wb") as stream:
            stream.write(raw)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(tmp, target)
    except BaseException:
        try:
            tmp.unlink(missing_ok=True)
        except OSError:
            pass
        raise


def _read_json(path: Path) -> dict:
    entry = _checked_path(path)
    if not stat.S_ISREG(entry.st_mode) or entry.st_size > MAX_QUEUE_BYTES:
        raise SystemIpaError(f"invalid state file: {path.name}", stage="system-rejected")
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError, UnicodeDecodeError) as error:
        raise SystemIpaError(f"corrupt state file {path.name}: {error}", stage="system-rejected") from error
    if not isinstance(data, dict):
        raise SystemIpaError(f"state file {path.name} must contain a JSON object", stage="system-rejected")
    return data


@contextmanager
def _queue_lock(root: Path, *, timeout_s: float = LOCK_TIMEOUT_S):
    """Hold an exclusive OS lock on ``ipa-queue/.queue.lock`` for one queue transaction."""
    _ensure_safe_dir(root, create=False)
    lock_path = root / QUEUE_LOCK_FILE
    if os.path.lexists(lock_path):
        entry = _checked_path(lock_path)
        if not stat.S_ISREG(entry.st_mode):
            raise PreflightError(f"unexpected non-regular queue lock file: {lock_path.name}")
    handle = lock_path.open("a+b")
    locked = False
    try:
        handle.seek(0, os.SEEK_END)
        if handle.tell() == 0:
            handle.write(b"\0")
            handle.flush()
        deadline = time.monotonic() + timeout_s
        while True:
            if _lock_handle(handle, blocking=False):
                locked = True
                break
            if time.monotonic() >= deadline:
                raise SystemIpaError(f"IPA queue is busy (lock timeout): {root}", stage="system-rejected")
            time.sleep(0.02)
        yield lock_path
    finally:
        if locked:
            _unlock_handle(handle)
        handle.close()


def _sha256_file(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def _load_environment(root: Path, system_data: Path, *, expected_env_id: str | None = None) -> dict:
    env_path = root / ENVIRONMENT_FILE
    if not os.path.lexists(env_path):
        raise EnvironmentMismatchError("environment is not initialized for this system-data volume")
    env = _read_json(env_path)
    if env.get("schema") != SCHEMA_VERSION:
        raise EnvironmentMismatchError(f"unsupported environment schema: {env.get('schema')!r}")
    env_id = _validate_env_id(env.get("env_id", ""))
    canonical = _canonical_root(system_data)
    recorded_root = env.get("data_root")
    if not isinstance(recorded_root, str) or os.path.normcase(recorded_root) != canonical:
        raise EnvironmentMismatchError(
            "queue environment binding does not match target system-data volume (cross-environment rejected)"
        )
    if expected_env_id is not None:
        _validate_env_id(expected_env_id)
        if env_id != expected_env_id:
            raise EnvironmentMismatchError(
                f"environment ID mismatch: expected {expected_env_id!r}, volume is bound to {env_id!r}"
            )
    return env


def _ensure_environment(root: Path, system_data: Path, *, env_id: str | None = None) -> dict:
    env_path = root / ENVIRONMENT_FILE
    if os.path.lexists(env_path):
        return _load_environment(root, system_data, expected_env_id=env_id)
    chosen = _validate_env_id(env_id) if env_id is not None else f"env-{uuid.uuid4().hex}"
    env = {
        "schema": SCHEMA_VERSION,
        "env_id": chosen,
        "data_root": _canonical_root(system_data),
        "created_at": _utc_now(),
    }
    _atomic_write_json(env_path, env)
    return env


def _empty_queue(env_id: str) -> dict:
    return {
        "schema": SCHEMA_VERSION,
        "env_id": env_id,
        "jobs": {},
        "installed_apps": {},
        "updated_at": _utc_now(),
    }


def _load_queue(root: Path, env_id: str) -> dict:
    path = root / QUEUE_FILE
    if not os.path.lexists(path):
        return _empty_queue(env_id)
    state = _read_json(path)
    if state.get("schema") != SCHEMA_VERSION or state.get("env_id") != env_id:
        raise EnvironmentMismatchError("queue state schema or environment ID mismatch")
    if not isinstance(state.get("jobs"), dict) or not isinstance(state.get("installed_apps"), dict):
        raise SystemIpaError("corrupt queue state structure", stage="system-rejected")
    for req_id, job in state["jobs"].items():
        if not isinstance(job, dict) or job.get("env_id") != env_id or job.get("request_id") != req_id:
            raise EnvironmentMismatchError(f"foreign or corrupt queue job entry: {req_id!r}")
    for bundle_id, app in state["installed_apps"].items():
        if not isinstance(app, dict) or app.get("env_id") != env_id or app.get("bundle_id") != bundle_id:
            raise EnvironmentMismatchError(f"foreign or corrupt installed app entry: {bundle_id!r}")
    return state


def _save_queue(root: Path, state: dict) -> None:
    state["updated_at"] = _utc_now()
    _atomic_write_json(root / QUEUE_FILE, state)


def _read_session(root: Path, env_id: str | None) -> dict | None:
    path = root / SESSION_FILE
    if not os.path.lexists(path):
        return None
    try:
        marker = _read_json(path)
    except SystemIpaError:
        return None
    if env_id is not None and marker.get("env_id") != env_id:
        return {"active": False, "stale": True, "env_mismatch": True, "marker": marker}
    pid = marker.get("pid")
    alive = is_pid_alive(pid) if isinstance(pid, int) else False
    return {
        "active": alive,
        "stale": not alive,
        "env_mismatch": False,
        "marker": marker,
    }


def session_status(system_data: Path, *, root: Path | None = None, env_id: str | None = None) -> dict:
    """Distinguish a running System Mode session (hot-install) from shutdown (offline-import)."""
    qroot = root if root is not None else queue_dir(system_data)
    marker_info = _read_session(qroot, env_id) if os.path.lexists(qroot) else None
    lock_held = probe_volume_session_lock(system_data)
    marker_active = bool(marker_info and marker_info["active"])
    running = marker_active or lock_held
    result = {
        "running": running,
        "delivery_mode": "hot-install" if running else "offline-import",
        "volume_lock_held": lock_held,
        "session_marker_active": marker_active,
        "session_marker_stale": bool(marker_info and marker_info["stale"]),
    }
    if marker_info and marker_active:
        result["session_id"] = marker_info["marker"].get("session_id")
        result["session_pid"] = marker_info["marker"].get("pid")
    return result


def _append_history(job: dict, event: str, **details) -> None:
    history = job.setdefault("history", [])
    record = {"at": _utc_now(), "event": event}
    record.update({k: v for k, v in details.items() if v is not None})
    history.append(record)
    # Keep per-job history bounded.
    if len(history) > 64:
        del history[:-64]


def _check_archive_members(archive: zipfile.ZipFile) -> int:
    entries = archive.infolist()
    if len(entries) > MAX_ARCHIVE_MEMBERS:
        raise PreflightError("IPA archive exceeds member count limit")
    total = 0
    seen_windows_paths: set[str] = set()
    for entry in entries:
        total += entry.file_size
        if total > ipa.MAX_INSTALL:
            raise PreflightError("uncompressed IPA exceeds installation budget")
        name = entry.filename
        if "\x00" in name or "\\" in name or name.startswith("/"):
            raise PreflightError(f"invalid archive path: {name!r}")
        if re.match(r"^[A-Za-z]:", name):
            raise PreflightError(f"drive-qualified archive path rejected: {name!r}")
        normalized = name.rstrip("/")
        raw_parts = [part for part in normalized.split("/") if part not in ("", ".")]
        if any(part == ".." for part in raw_parts):
            raise PreflightError(f"path traversal in IPA archive: {name!r}")
        mode = entry.external_attr >> 16
        file_type = stat.S_IFMT(mode)
        if stat.S_ISLNK(mode):
            raise PreflightError(f"symlink entry rejected in System Mode IPA: {name!r}")
        if file_type not in (0, stat.S_IFREG, stat.S_IFDIR):
            raise PreflightError(f"non-regular archive member rejected: {name!r}")
        if entry.is_dir():
            continue
        for part in raw_parts:
            try:
                ipa.component(part)
            except ValueError as error:
                raise PreflightError(str(error)) from error
        win_key = "/".join(part.casefold() for part in raw_parts)
        if win_key in seen_windows_paths:
            raise PreflightError(f"duplicate Windows path in IPA archive: {name!r}")
        seen_windows_paths.add(win_key)
    return total


def _inspect_macho_signature_and_groups(slice_bytes: bytes) -> tuple[bool, list[str]]:
    """Validate LC_CODE_SIGNATURE bounds if present and return informational group hints."""
    if len(slice_bytes) < 32:
        raise PreflightError("truncated ARM64 Mach-O slice")
    magic, cpu, _, _, ncmds, sizeofcmds = struct.unpack_from("<6I", slice_bytes, 0)
    if (magic, cpu) != (ipa.upstream.MH_MAGIC_64, ipa.upstream.ARM64):
        raise PreflightError("executable slice is not 64-bit ARM64")
    end = 32 + sizeofcmds
    if end > len(slice_bytes) or ncmds > sizeofcmds // 8:
        raise PreflightError("invalid Mach-O load command table")
    offset = 32
    sig_range = None
    for _ in range(ncmds):
        cmd, length = struct.unpack_from("<II", slice_bytes, offset)
        if length < 8 or offset + length > end:
            raise PreflightError("invalid Mach-O load command")
        if cmd == 0x1D:  # LC_CODE_SIGNATURE
            if length != 16:
                raise PreflightError("invalid LC_CODE_SIGNATURE command size")
            dataoff, datasize = struct.unpack_from("<II", slice_bytes, offset + 8)
            if dataoff < end or dataoff + datasize > len(slice_bytes):
                raise PreflightError("LC_CODE_SIGNATURE exceeds executable bounds")
            sig_range = (dataoff, datasize)
        offset += length
    if sig_range is None:
        return False, []
    start, size = sig_range
    if size >= 12:
        sb_magic, sb_len, sb_count = struct.unpack_from(">III", slice_bytes, start)
        if sb_magic == 0xFADE0CC0 and (sb_len > size or sb_count > 128 or 12 + sb_count * 8 > sb_len):
            raise PreflightError("malformed code signature superblob")
    return True, ipa.group_hints(slice_bytes, start, size)


def preflight_ipa(ipa_path: Path) -> dict:
    """Validate an IPA using ``ipa.py`` checks plus strict System Mode symlink/reparse rejection."""
    path = Path(os.path.abspath(ipa_path))
    try:
        ipa.check_library(path.parent)
    except FileNotFoundError as error:
        raise PreflightError(f"IPA file does not exist: {path}") from error
    except ValueError as error:
        raise PreflightError(str(error)) from error
    try:
        entry = _checked_path(path)
    except FileNotFoundError as error:
        raise PreflightError(f"IPA file does not exist: {path}") from error
    if not stat.S_ISREG(entry.st_mode):
        raise PreflightError(f"IPA path is not a regular file: {path.name}")
    if entry.st_size <= 0 or entry.st_size > ipa.MAX_INSTALL:
        raise PreflightError("IPA file size is outside allowed bounds")

    package_sha256 = _sha256_file(path)
    try:
        with zipfile.ZipFile(path) as archive:
            total_uncompressed = _check_archive_members(archive)
            err_buf = io.StringIO()
            try:
                with redirect_stderr(err_buf):
                    root, members, info, executable, slices = ipa.upstream.preflight(archive)
            except SystemExit as exit_err:
                detail = err_buf.getvalue().strip() or f"preflight failed (code {exit_err.code})"
                detail = detail.removeprefix("error: ")
                raise PreflightError(detail) from None

            bundle_id = _validate_bundle_id(info.get("CFBundleIdentifier", ""))
            try:
                exe_name = ipa.component(info.get("CFBundleExecutable"))
            except ValueError as error:
                raise PreflightError(str(error)) from error

            with archive.open(executable) as source:
                def subtype(pair: tuple[int, int]) -> int:
                    source.seek(pair[0] + 8)
                    return struct.unpack("<I", source.read(4))[0] & 0xFFFFFF

                start, size = min(slices, key=subtype)
                if size <= 0 or size > ipa.MAX_IMAGE:
                    raise PreflightError("executable exceeds runtime budget")
                slice_bytes = ipa.upstream.read_at(source, start, size, executable.file_size)

            has_signature, group_hints = _inspect_macho_signature_and_groups(slice_bytes)

            helpers: dict[str, str] = {}
            for key, item in members.items():
                relative = key.removeprefix(root)
                if relative == exe_name:
                    continue
                if not 32 <= item.file_size <= ipa.MAX_IMAGE:
                    continue
                with archive.open(item) as stream:
                    header = stream.read(32)
                    if (len(header) != 32
                            or struct.unpack_from("<II", header) != (ipa.upstream.MH_MAGIC_64, ipa.upstream.ARM64)
                            or struct.unpack_from("<I", header, 12)[0] != 2):  # MH_EXECUTE
                        continue
                    try:
                        helper_path = ipa.spawn_helper_path(relative)
                    except ValueError as error:
                        # Nested bundles (.app/.appex/.xpc) cannot inherit the app identity; skip as in ipa.py.
                        if "nested bundle" in str(error):
                            continue
                        raise PreflightError(str(error)) from error
                    if len(helpers) >= ipa.MAX_SPAWN_HELPERS:
                        continue
                    digest = hashlib.sha256(header)
                    for chunk in iter(lambda: stream.read(65536), b""):
                        digest.update(chunk)
                    helpers[helper_path] = digest.hexdigest()
    except PreflightError:
        raise
    except (OSError, ValueError, EOFError, RuntimeError, zipfile.BadZipFile, zlib.error,
            struct.error, *ipa.PLIST_ERRORS) as error:
        raise PreflightError(f"invalid IPA: {error}") from error

    return {
        "bundle_id": bundle_id,
        "executable": exe_name,
        "version": str(info.get("CFBundleShortVersionString", "")),
        "build": str(info.get("CFBundleVersion", "")),
        "min_os": str(info.get("MinimumOSVersion", "")),
        "package_sha256": package_sha256,
        "package_size": entry.st_size,
        "uncompressed_size": total_uncompressed,
        "has_code_signature": has_signature,
        "entitlement_group_hints": group_hints,
        "spawn_helpers": helpers,
        "member_count": len(members),
    }


def _safe_rmtree(path: Path) -> None:
    if not os.path.lexists(path):
        return
    entry = ipa.checked(path)
    if stat.S_ISDIR(entry.st_mode):
        for child in list(path.iterdir()):
            _safe_rmtree(child)
        path.rmdir()
    else:
        path.unlink()


def _cleanup_job_temp_dirs(staging: Path, request_id: str) -> list[str]:
    removed: list[str] = []
    if not os.path.lexists(staging):
        return removed
    prefix = f"tmp-{request_id}-"
    for entry in list(staging.iterdir()):
        if entry.name.startswith(prefix):
            try:
                _safe_rmtree(entry)
                removed.append(entry.name)
            except (OSError, ValueError):
                pass
    return removed


def _cleanup_staged_package(staging: Path, request_id: str) -> bool:
    pkg = staging / f"{request_id}.ipa"
    if not os.path.lexists(pkg):
        return False
    try:
        ipa.checked(pkg)
        pkg.unlink()
        return True
    except (OSError, ValueError):
        return False


def _stage_ipa(staging: Path, request_id: str, source_path: Path, expected_sha256: str) -> Path:
    _ensure_safe_dir(staging, create=True)
    target = staging / f"{request_id}.ipa"
    tmp = staging / f".{request_id}.tmp-{uuid.uuid4().hex}"
    try:
        with source_path.open("rb") as src, tmp.open("xb") as dst:
            shutil.copyfileobj(src, dst, length=1024 * 1024)
            dst.flush()
            os.fsync(dst.fileno())
        if _sha256_file(tmp) != expected_sha256:
            raise PreflightError("IPA changed while staging (SHA-256 mismatch)")
        os.replace(tmp, target)
    except BaseException:
        try:
            tmp.unlink(missing_ok=True)
        except OSError:
            pass
        raise
    return target


def _recover_locked(root: Path, system_data: Path, state: dict, env_id: str, *, force: bool = False) -> list[dict]:
    """Recover interrupted in-flight jobs without touching installed apps or user data."""
    staging = root / STAGING_DIR
    session = session_status(system_data, root=root, env_id=env_id)
    recovered: list[dict] = []
    active_request_ids: set[str] = set()

    for req_id, job in state["jobs"].items():
        status = job.get("status")
        if status not in IN_FLIGHT_STATES:
            continue
        worker_pid = job.get("worker_pid")
        worker_session = job.get("worker_session_id")
        alive = False
        if not force:
            if isinstance(worker_pid, int) and is_pid_alive(worker_pid):
                alive = True
            elif session["running"] and worker_session and worker_session == session.get("session_id"):
                alive = True
        if alive:
            active_request_ids.add(req_id)
            continue

        cleaned = _cleanup_job_temp_dirs(staging, req_id)
        job["temp_dir"] = None
        job["worker_pid"] = None
        job["worker_session_id"] = None
        job["recovery_count"] = int(job.get("recovery_count", 0)) + 1

        if status == "installing":
            staged_name = job.get("staged_file")
            staged_path = (staging / staged_name) if isinstance(staged_name, str) else None
            staged_ok = False
            if staged_path is not None and staged_path.is_file():
                try:
                    _checked_path(staged_path)
                    staged_ok = _sha256_file(staged_path) == job.get("package_sha256")
                except (OSError, SystemIpaError):
                    staged_ok = False
            if staged_ok and job["recovery_count"] <= MAX_RECOVERY_ATTEMPTS:
                job["status"] = "pending-install"
                job["failure_stage"] = None
                job["error"] = None
                _append_history(job, "recovered-to-pending", from_status=status, cleaned_temp=cleaned)
                new_status = "pending-install"
            else:
                _cleanup_staged_package(staging, req_id)
                job["staged_file"] = None
                job["status"] = "failed"
                job["failure_stage"] = "system-rejected"
                job["error"] = (
                    "interrupted install exceeded recovery budget"
                    if staged_ok
                    else "interrupted install staged payload missing or corrupt"
                )
                _append_history(job, "recovered-to-failed", from_status=status, cleaned_temp=cleaned,
                                error=job["error"])
                new_status = "failed"
        else:
            if job["recovery_count"] <= MAX_RECOVERY_ATTEMPTS:
                job["status"] = "pending-uninstall"
                job["failure_stage"] = None
                job["error"] = None
                _append_history(job, "recovered-to-pending", from_status=status, cleaned_temp=cleaned)
                new_status = "pending-uninstall"
            else:
                job["status"] = "failed"
                job["failure_stage"] = "system-rejected"
                job["error"] = "interrupted uninstall exceeded recovery budget"
                _append_history(job, "recovered-to-failed", from_status=status, cleaned_temp=cleaned,
                                error=job["error"])
                new_status = "failed"
        recovered.append({
            "request_id": req_id,
            "bundle_id": job["bundle_id"],
            "from_status": status,
            "to_status": new_status,
            "cleaned_temp": cleaned,
        })

    # Clean orphaned tmp-* directories not belonging to any live in-flight job.
    if os.path.lexists(staging):
        for entry in list(staging.iterdir()):
            if not entry.name.startswith("tmp-"):
                continue
            owned = any(entry.name.startswith(f"tmp-{rid}-") for rid in active_request_ids)
            if not owned:
                try:
                    _safe_rmtree(entry)
                    recovered.append({"orphan_temp_removed": entry.name})
                except (OSError, ValueError):
                    pass

    return recovered


def _install_request_id(env_id: str, bundle_id: str, package_sha256: str) -> str:
    return hashlib.sha256(f"install\0{env_id}\0{bundle_id}\0{package_sha256}".encode("utf-8")).hexdigest()[:24]


def _uninstall_request_id(env_id: str, bundle_id: str) -> str:
    return hashlib.sha256(f"uninstall\0{env_id}\0{bundle_id}".encode("utf-8")).hexdigest()[:24]


def init_environment(system_data: Path, *, env_id: str | None = None) -> dict:
    root = _check_system_data_tree(system_data, create_queue=True)
    with _queue_lock(root):
        env = _ensure_environment(root, system_data, env_id=env_id)
        if not os.path.lexists(root / QUEUE_FILE):
            _save_queue(root, _empty_queue(env["env_id"]))
        return {
            "ok": True,
            "env_id": env["env_id"],
            "queue_dir": str(root),
            "session": session_status(system_data, root=root, env_id=env["env_id"]),
        }


def begin_session(system_data: Path, *, env_id: str | None = None, pid: int | None = None,
                  mode: str = "boot") -> dict:
    root = _check_system_data_tree(system_data, create_queue=True)
    session_pid = os.getpid() if pid is None else pid
    if not isinstance(session_pid, int) or session_pid <= 0:
        raise SystemIpaError("invalid session pid", stage="preflight")
    with _queue_lock(root):
        env = _ensure_environment(root, system_data, env_id=env_id)
        marker = {
            "schema": SCHEMA_VERSION,
            "env_id": env["env_id"],
            "session_id": f"sess-{uuid.uuid4().hex}",
            "pid": session_pid,
            "mode": mode,
            "started_at": _utc_now(),
        }
        _atomic_write_json(root / SESSION_FILE, marker)
        return {"ok": True, "env_id": env["env_id"], "session": marker}


def end_session(system_data: Path, *, env_id: str | None = None, session_id: str | None = None) -> dict:
    root = _check_system_data_tree(system_data, create_queue=False)
    if not os.path.lexists(root):
        return {"ok": True, "cleared": False}
    with _queue_lock(root):
        env = _load_environment(root, system_data, expected_env_id=env_id)
        path = root / SESSION_FILE
        if not os.path.lexists(path):
            return {"ok": True, "env_id": env["env_id"], "cleared": False}
        marker = _read_json(path)
        if session_id is not None and marker.get("session_id") != session_id:
            raise SystemIpaError("session ID mismatch when clearing session marker", stage="system-rejected")
        path.unlink()
        return {"ok": True, "env_id": env["env_id"], "cleared": True}


def enqueue_install(system_data: Path, ipa_path: Path, *, env_id: str | None = None,
                    expected_bundle_id: str | None = None) -> dict:
    # Check system-data tree and environment binding BEFORE staging any bytes.
    data = Path(os.path.abspath(system_data))
    root = _check_system_data_tree(data, create_queue=False)
    if os.path.lexists(root / ENVIRONMENT_FILE):
        _load_environment(root, data, expected_env_id=env_id)

    # Full preflight & SHA-256 strictly before creating/modifying staging or queue.json.
    meta = preflight_ipa(ipa_path)
    bundle_id = meta["bundle_id"]
    if expected_bundle_id is not None:
        _validate_bundle_id(expected_bundle_id)
        if bundle_id != expected_bundle_id:
            raise PreflightError(
                f"IPA bundle identifier {bundle_id!r} does not match expected {expected_bundle_id!r}"
            )

    root = _check_system_data_tree(data, create_queue=True)
    with _queue_lock(root):
        env = _ensure_environment(root, data, env_id=env_id)
        bound_env = env["env_id"]
        state = _load_queue(root, bound_env)
        session = session_status(data, root=root, env_id=bound_env)
        delivery = session["delivery_mode"]

        # Reject conflicting active operations on the same bundle_id.
        for existing in state["jobs"].values():
            if existing["bundle_id"] != bundle_id:
                continue
            if existing["status"] in ACTIVE_STATES:
                if (existing["operation"] == "install"
                        and existing.get("package_sha256") == meta["package_sha256"]):
                    return {
                        "ok": True,
                        "idempotent": True,
                        "delivery_mode": existing.get("delivery_mode", delivery),
                        "session_running": session["running"],
                        "message": (
                            "identical package already queued for System Mode installation"
                            if existing["status"] == "pending-install"
                            else "identical package is currently installing"
                        ),
                        "job": existing,
                    }
                raise SystemIpaError(
                    f"bundle {bundle_id} already has active request {existing['request_id']} "
                    f"({existing['status']})",
                    stage="system-rejected",
                )

        # Idempotent if the exact same bundle & SHA-256 is already confirmed installed.
        installed = state["installed_apps"].get(bundle_id)
        if installed and installed.get("package_sha256") == meta["package_sha256"]:
            req_id = installed.get("request_id")
            job = state["jobs"].get(req_id)
            return {
                "ok": True,
                "idempotent": True,
                "delivery_mode": delivery,
                "session_running": session["running"],
                "message": "identical package is already installed and LaunchServices-registered",
                "installed": installed,
                "job": job,
            }

        req_id = _install_request_id(bound_env, bundle_id, meta["package_sha256"])
        staging = root / STAGING_DIR
        staged_path = _stage_ipa(staging, req_id, Path(os.path.abspath(ipa_path)), meta["package_sha256"])
        now = _utc_now()
        prior = state["jobs"].get(req_id)
        if prior is not None:
            prior.update({
                "status": "pending-install",
                "operation": "install",
                "delivery_mode": delivery,
                "staged_file": staged_path.name,
                "temp_dir": None,
                "failure_stage": None,
                "error": None,
                "registration_confirmed": False,
                "ls_registration_id": None,
                "icon_refreshed": False,
                "worker_pid": None,
                "worker_session_id": None,
                "updated_at": now,
                "attempt": int(prior.get("attempt", 1)) + 1,
            })
            _append_history(prior, "re-enqueued", delivery_mode=delivery, sha256=meta["package_sha256"])
            job = prior
        else:
            job = {
                "request_id": req_id,
                "env_id": bound_env,
                "operation": "install",
                "status": "pending-install",
                "delivery_mode": delivery,
                "bundle_id": bundle_id,
                "executable": meta["executable"],
                "version": meta["version"],
                "build": meta["build"],
                "min_os": meta["min_os"],
                "package_sha256": meta["package_sha256"],
                "package_size": meta["package_size"],
                "uncompressed_size": meta["uncompressed_size"],
                "has_code_signature": meta["has_code_signature"],
                "entitlement_group_hints": meta["entitlement_group_hints"],
                "spawn_helpers": meta["spawn_helpers"],
                "staged_file": staged_path.name,
                "temp_dir": None,
                "registration_confirmed": False,
                "ls_registration_id": None,
                "icon_refreshed": False,
                "failure_stage": None,
                "error": None,
                "attempt": 1,
                "recovery_count": 0,
                "worker_pid": None,
                "worker_session_id": None,
                "created_at": now,
                "updated_at": now,
                "history": [{"at": now, "event": "enqueued", "delivery_mode": delivery,
                             "sha256": meta["package_sha256"]}],
            }
            state["jobs"][req_id] = job
        _save_queue(root, state)

    message = (
        "queued for hot-install in the active System Mode session; awaiting LaunchServices registration"
        if delivery == "hot-install"
        else "offline import queued as pending-install; registration will be confirmed on next System Mode boot"
    )
    return {
        "ok": True,
        "idempotent": False,
        "delivery_mode": delivery,
        "session_running": session["running"],
        "message": message,
        "job": job,
    }


def enqueue_uninstall(system_data: Path, bundle_id: str, *, env_id: str | None = None) -> dict:
    _validate_bundle_id(bundle_id)
    data = Path(os.path.abspath(system_data))
    root = _check_system_data_tree(data, create_queue=False)
    if not os.path.lexists(root / ENVIRONMENT_FILE):
        raise EnvironmentMismatchError("environment is not initialized for this system-data volume")
    with _queue_lock(root):
        env = _load_environment(root, data, expected_env_id=env_id)
        bound_env = env["env_id"]
        state = _load_queue(root, bound_env)
        session = session_status(data, root=root, env_id=bound_env)
        delivery = session["delivery_mode"]

        # Do NOT treat standalone app library records as System Mode installed credentials.
        if bundle_id not in state["installed_apps"]:
            raise SystemIpaError(
                f"bundle {bundle_id} is not registered as installed in this System Mode environment",
                stage="system-rejected",
            )

        for existing in state["jobs"].values():
            if existing["bundle_id"] != bundle_id:
                continue
            if existing["status"] in ACTIVE_STATES:
                if existing["operation"] == "uninstall":
                    return {
                        "ok": True,
                        "idempotent": True,
                        "delivery_mode": existing.get("delivery_mode", delivery),
                        "session_running": session["running"],
                        "message": "uninstall already queued for this bundle",
                        "job": existing,
                    }
                raise SystemIpaError(
                    f"bundle {bundle_id} already has active request {existing['request_id']} "
                    f"({existing['status']})",
                    stage="system-rejected",
                )

        installed = state["installed_apps"][bundle_id]
        req_id = _uninstall_request_id(bound_env, bundle_id)
        now = _utc_now()
        prior = state["jobs"].get(req_id)
        if prior is not None:
            prior.update({
                "status": "pending-uninstall",
                "operation": "uninstall",
                "delivery_mode": delivery,
                "target_package_sha256": installed.get("package_sha256"),
                "failure_stage": None,
                "error": None,
                "unregistration_confirmed": False,
                "ls_unregistration_id": None,
                "worker_pid": None,
                "worker_session_id": None,
                "temp_dir": None,
                "updated_at": now,
                "attempt": int(prior.get("attempt", 1)) + 1,
            })
            _append_history(prior, "re-enqueued-uninstall", delivery_mode=delivery)
            job = prior
        else:
            job = {
                "request_id": req_id,
                "env_id": bound_env,
                "operation": "uninstall",
                "status": "pending-uninstall",
                "delivery_mode": delivery,
                "bundle_id": bundle_id,
                "target_package_sha256": installed.get("package_sha256"),
                "temp_dir": None,
                "unregistration_confirmed": False,
                "ls_unregistration_id": None,
                "failure_stage": None,
                "error": None,
                "attempt": 1,
                "recovery_count": 0,
                "worker_pid": None,
                "worker_session_id": None,
                "created_at": now,
                "updated_at": now,
                "history": [{"at": now, "event": "enqueued-uninstall", "delivery_mode": delivery}],
            }
            state["jobs"][req_id] = job
        _save_queue(root, state)

    return {
        "ok": True,
        "idempotent": False,
        "delivery_mode": delivery,
        "session_running": session["running"],
        "message": (
            "queued for hot-uninstall in active System Mode session"
            if delivery == "hot-install"
            else "offline uninstall queued as pending-uninstall; will execute on next System Mode boot"
        ),
        "job": job,
    }


def recover_queue(system_data: Path, *, env_id: str | None = None, force: bool = False) -> dict:
    data = Path(os.path.abspath(system_data))
    root = _check_system_data_tree(data, create_queue=False)
    if not os.path.lexists(root / ENVIRONMENT_FILE):
        return {"ok": True, "initialized": False, "recovered": []}
    with _queue_lock(root):
        env = _load_environment(root, data, expected_env_id=env_id)
        state = _load_queue(root, env["env_id"])
        recovered = _recover_locked(root, data, state, env["env_id"], force=force)
        if recovered:
            _save_queue(root, state)
        return {"ok": True, "initialized": True, "env_id": env["env_id"], "recovered": recovered}


def process_next(system_data: Path, *, env_id: str | None = None, worker_pid: int | None = None,
                 session_id: str | None = None) -> dict:
    """Recover dead-owner jobs, then claim the oldest pending request atomically."""
    data = Path(os.path.abspath(system_data))
    root = _check_system_data_tree(data, create_queue=False)
    if not os.path.lexists(root / ENVIRONMENT_FILE):
        return {"ok": True, "initialized": False, "job": None, "recovered": []}
    pid = os.getpid() if worker_pid is None else worker_pid
    with _queue_lock(root):
        env = _load_environment(root, data, expected_env_id=env_id)
        bound_env = env["env_id"]
        state = _load_queue(root, bound_env)
        recovered = _recover_locked(root, data, state, bound_env)

        pending = [job for job in state["jobs"].values() if job["status"] in PENDING_STATES]
        pending.sort(key=lambda item: (item.get("created_at", ""), item["request_id"]))
        if not pending:
            if recovered:
                _save_queue(root, state)
            return {"ok": True, "initialized": True, "env_id": bound_env, "job": None, "recovered": recovered}

        job = pending[0]
        staging = root / STAGING_DIR
        now = _utc_now()
        if job["operation"] == "install":
            staged_name = job.get("staged_file")
            staged_path = (staging / staged_name) if isinstance(staged_name, str) else None
            if staged_path is None or not staged_path.is_file():
                job["status"] = "failed"
                job["failure_stage"] = "preflight"
                job["error"] = "staged IPA payload is missing"
                job["updated_at"] = now
                _append_history(job, "failed", stage="preflight", error=job["error"])
                _save_queue(root, state)
                raise PreflightError(job["error"])
            _checked_path(staged_path)
            if _sha256_file(staged_path) != job["package_sha256"]:
                _cleanup_staged_package(staging, job["request_id"])
                job["staged_file"] = None
                job["status"] = "failed"
                job["failure_stage"] = "preflight"
                job["error"] = "staged IPA SHA-256 verification failed"
                job["updated_at"] = now
                _append_history(job, "failed", stage="preflight", error=job["error"])
                _save_queue(root, state)
                raise PreflightError(job["error"])
            tmp_dir = staging / f"tmp-{job['request_id']}-{uuid.uuid4().hex[:12]}"
            tmp_dir.mkdir()
            job["status"] = "installing"
            job["temp_dir"] = tmp_dir.name
        else:
            job["status"] = "uninstalling"
            job["temp_dir"] = None

        job["worker_pid"] = pid
        job["worker_session_id"] = session_id
        job["updated_at"] = now
        _append_history(job, "claimed", new_status=job["status"], worker_pid=pid)
        _save_queue(root, state)
        return {
            "ok": True,
            "initialized": True,
            "env_id": bound_env,
            "recovered": recovered,
            "job": job,
            "staged_path": str(staging / job["staged_file"]) if job.get("staged_file") else None,
            "temp_path": str(staging / job["temp_dir"]) if job.get("temp_dir") else None,
        }


def acknowledge(system_data: Path, request_id: str, *, result: str, env_id: str | None = None,
                ls_registered: bool = False, ls_registration_id: str | None = None,
                ls_unregistered: bool = False, ls_unregistration_id: str | None = None,
                icon_refreshed: bool = False, stage: str | None = None, error: str | None = None) -> dict:
    """Confirm or fail an in-flight request.

    Transitioning to ``installed`` requires explicit LaunchServices registration
    confirmation (``ls_registered=True`` and a non-empty ``ls_registration_id``).
    """
    _validate_request_id(request_id)
    if result not in ("installed", "uninstalled", "failed"):
        raise SystemIpaError(f"invalid ack result: {result!r}", stage="preflight")

    data = Path(os.path.abspath(system_data))
    root = _check_system_data_tree(data, create_queue=False)
    with _queue_lock(root):
        env = _load_environment(root, data, expected_env_id=env_id)
        bound_env = env["env_id"]
        state = _load_queue(root, bound_env)
        job = state["jobs"].get(request_id)
        if job is None:
            raise SystemIpaError(f"unknown request id: {request_id}", stage="system-rejected")
        staging = root / STAGING_DIR
        now = _utc_now()

        if result == "installed":
            if job["status"] != "installing":
                raise SystemIpaError(
                    f"cannot confirm installed from state {job['status']!r}", stage="system-rejected"
                )
            if not ls_registered or not isinstance(ls_registration_id, str) or not ls_registration_id.strip():
                raise SystemIpaError(
                    "explicit LaunchServices registration confirmation (--ls-registered and "
                    "--ls-registration-id) is required before marking installed",
                    stage="registration",
                )
            bundle_id = job["bundle_id"]
            _cleanup_job_temp_dirs(staging, request_id)
            _cleanup_staged_package(staging, request_id)
            job["temp_dir"] = None
            job["staged_file"] = None
            job["worker_pid"] = None
            job["worker_session_id"] = None
            job["status"] = "installed"
            job["registration_confirmed"] = True
            job["ls_registration_id"] = ls_registration_id.strip()
            job["icon_refreshed"] = bool(icon_refreshed)
            job["failure_stage"] = None
            job["error"] = None
            job["updated_at"] = now
            _append_history(job, "installed", ls_registration_id=job["ls_registration_id"],
                            icon_refreshed=bool(icon_refreshed))
            # Single entry keyed strictly by bundle_id: never creates duplicate entries or duplicate icons.
            state["installed_apps"][bundle_id] = {
                "env_id": bound_env,
                "bundle_id": bundle_id,
                "request_id": request_id,
                "package_sha256": job["package_sha256"],
                "executable": job["executable"],
                "version": job["version"],
                "build": job["build"],
                "spawn_helpers": job.get("spawn_helpers", {}),
                "ls_registration_id": job["ls_registration_id"],
                "registration_confirmed": True,
                "icon_slot": bundle_id,
                "icon_refreshed": bool(icon_refreshed),
                "installed_at": now,
            }
            _save_queue(root, state)
            return {"ok": True, "env_id": bound_env, "job": job, "installed": state["installed_apps"][bundle_id]}

        if result == "uninstalled":
            if job["status"] != "uninstalling":
                raise SystemIpaError(
                    f"cannot confirm uninstalled from state {job['status']!r}", stage="system-rejected"
                )
            if not ls_unregistered:
                raise SystemIpaError(
                    "explicit LaunchServices unregistration confirmation (--ls-unregistered) is required",
                    stage="registration",
                )
            bundle_id = job["bundle_id"]
            _cleanup_job_temp_dirs(staging, request_id)
            job["temp_dir"] = None
            job["worker_pid"] = None
            job["worker_session_id"] = None
            job["status"] = "uninstalled"
            job["unregistration_confirmed"] = True
            job["ls_unregistration_id"] = (ls_unregistration_id or "").strip() or None
            job["failure_stage"] = None
            job["error"] = None
            job["updated_at"] = now
            _append_history(job, "uninstalled", ls_unregistration_id=job["ls_unregistration_id"])
            state["installed_apps"].pop(bundle_id, None)
            _save_queue(root, state)
            return {"ok": True, "env_id": bound_env, "job": job, "user_data_preserved": True}

        # result == "failed"
        if job["status"] not in IN_FLIGHT_STATES:
            raise SystemIpaError(
                f"cannot report failure from state {job['status']!r}", stage="system-rejected"
            )
        if stage not in FAILURE_STAGES:
            raise SystemIpaError(
                f"failure stage must be one of {', '.join(FAILURE_STAGES)}", stage="preflight"
            )
        _cleanup_job_temp_dirs(staging, request_id)
        if job["operation"] == "install":
            _cleanup_staged_package(staging, request_id)
            job["staged_file"] = None
        job["temp_dir"] = None
        job["worker_pid"] = None
        job["worker_session_id"] = None
        job["status"] = "failed"
        job["failure_stage"] = stage
        job["error"] = (error or f"failed at stage {stage}").strip()
        job["updated_at"] = now
        _append_history(job, "failed", stage=stage, error=job["error"])
        _save_queue(root, state)
        return {"ok": True, "env_id": bound_env, "job": job}


def cancel_request(system_data: Path, request_id: str, *, env_id: str | None = None) -> dict:
    _validate_request_id(request_id)
    data = Path(os.path.abspath(system_data))
    root = _check_system_data_tree(data, create_queue=False)
    with _queue_lock(root):
        env = _load_environment(root, data, expected_env_id=env_id)
        bound_env = env["env_id"]
        state = _load_queue(root, bound_env)
        job = state["jobs"].get(request_id)
        if job is None:
            raise SystemIpaError(f"unknown request id: {request_id}", stage="system-rejected")
        if job["status"] not in PENDING_STATES:
            raise SystemIpaError(
                f"cannot cancel request in state {job['status']!r}; only pending requests may be cancelled",
                stage="system-rejected",
            )
        if job["operation"] == "install":
            _cleanup_staged_package(root / STAGING_DIR, request_id)
            job["staged_file"] = None
        job["status"] = "cancelled"
        job["updated_at"] = _utc_now()
        _append_history(job, "cancelled")
        _save_queue(root, state)
        return {"ok": True, "env_id": bound_env, "job": job}


def get_status(system_data: Path, *, env_id: str | None = None, request_id: str | None = None,
               bundle_id: str | None = None) -> dict:
    data = Path(os.path.abspath(system_data))
    root = _check_system_data_tree(data, create_queue=False)
    if not os.path.lexists(root / ENVIRONMENT_FILE):
        if env_id is not None:
            _validate_env_id(env_id)
        return {
            "ok": True,
            "initialized": False,
            "env_id": None,
            "session": session_status(data, root=root),
            "jobs": [],
            "installed_apps": [],
        }
    env = _load_environment(root, data, expected_env_id=env_id)
    bound_env = env["env_id"]
    state = _load_queue(root, bound_env)
    if request_id is not None:
        _validate_request_id(request_id)
        job = state["jobs"].get(request_id)
        if job is None:
            raise SystemIpaError(f"unknown request id: {request_id}", stage="system-rejected")
        jobs = [job]
    elif bundle_id is not None:
        _validate_bundle_id(bundle_id)
        jobs = [job for job in state["jobs"].values() if job["bundle_id"] == bundle_id]
    else:
        jobs = list(state["jobs"].values())
    jobs.sort(key=lambda item: (item.get("created_at", ""), item["request_id"]))
    apps = [app for app in state["installed_apps"].values() if bundle_id is None or app["bundle_id"] == bundle_id]
    apps.sort(key=lambda item: item["bundle_id"])
    return {
        "ok": True,
        "initialized": True,
        "env_id": bound_env,
        "session": session_status(data, root=root, env_id=bound_env),
        "jobs": jobs,
        "installed_apps": apps,
    }


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system-data", type=Path, required=True,
                        help="target environment's System Mode --system-data volume")
    parser.add_argument("--env-id", help="explicit environment ID binding (rejected on mismatch)")
    actions = parser.add_subparsers(dest="action", required=True)

    actions.add_parser("init", help="initialize queue metadata and environment binding")

    sess_start = actions.add_parser("session-start", help="record an active System Mode session marker")
    sess_start.add_argument("--pid", type=int, help="host process PID owning the running session")
    sess_start.add_argument("--mode", default="boot")

    sess_stop = actions.add_parser("session-stop", help="clear the active System Mode session marker")
    sess_stop.add_argument("--session-id")

    inst = actions.add_parser("enqueue-install", help="preflight, stage, and queue an IPA for System Mode")
    inst.add_argument("--expected-id", help="require matching CFBundleIdentifier")
    inst.add_argument("ipa", type=Path)

    uninst = actions.add_parser("enqueue-uninstall", help="queue uninstall of a System Mode registered bundle")
    uninst.add_argument("bundle_id")

    st = actions.add_parser("status", help="show queue and session status")
    sel = st.add_mutually_exclusive_group()
    sel.add_argument("--request-id")
    sel.add_argument("--bundle-id")

    actions.add_parser("list", help="list all queued jobs and registered System Mode apps")

    cancel = actions.add_parser("cancel", help="cancel a pending install or uninstall request")
    cancel.add_argument("request_id")

    nxt = actions.add_parser("process-next", help="recover dead-owner jobs and claim the oldest pending request")
    nxt.add_argument("--worker-pid", type=int)
    nxt.add_argument("--session-id")

    rec = actions.add_parser("recover", help="recover interrupted installing/uninstalling jobs and temp payloads")
    rec.add_argument("--force", action="store_true",
                     help="recover in-flight jobs even if worker PID appears alive (offline maintenance)")

    ack = actions.add_parser("ack", help="confirm or fail an in-flight request")
    ack.add_argument("request_id")
    ack.add_argument("--result", choices=("installed", "uninstalled", "failed"), required=True)
    ack.add_argument("--ls-registered", action="store_true",
                     help="explicit LaunchServices registration confirmation (required for --result installed)")
    ack.add_argument("--ls-registration-id", help="LaunchServices registration identifier/token")
    ack.add_argument("--ls-unregistered", action="store_true",
                     help="explicit LaunchServices unregistration confirmation (required for --result uninstalled)")
    ack.add_argument("--ls-unregistration-id")
    ack.add_argument("--icon-refreshed", action="store_true", help="SpringBoard icon cache refreshed")
    ack.add_argument("--stage", choices=FAILURE_STAGES, help="failure stage when --result failed")
    ack.add_argument("--error", help="human-readable error detail when --result failed")
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = _build_parser()
    cli = parser.parse_args(argv)
    try:
        if cli.action == "init":
            payload = init_environment(cli.system_data, env_id=cli.env_id)
        elif cli.action == "session-start":
            payload = begin_session(cli.system_data, env_id=cli.env_id, pid=cli.pid, mode=cli.mode)
        elif cli.action == "session-stop":
            payload = end_session(cli.system_data, env_id=cli.env_id, session_id=cli.session_id)
        elif cli.action == "enqueue-install":
            payload = enqueue_install(cli.system_data, cli.ipa, env_id=cli.env_id,
                                      expected_bundle_id=cli.expected_id)
        elif cli.action == "enqueue-uninstall":
            payload = enqueue_uninstall(cli.system_data, cli.bundle_id, env_id=cli.env_id)
        elif cli.action == "status":
            payload = get_status(cli.system_data, env_id=cli.env_id,
                                 request_id=cli.request_id, bundle_id=cli.bundle_id)
        elif cli.action == "list":
            payload = get_status(cli.system_data, env_id=cli.env_id)
        elif cli.action == "cancel":
            payload = cancel_request(cli.system_data, cli.request_id, env_id=cli.env_id)
        elif cli.action == "process-next":
            payload = process_next(cli.system_data, env_id=cli.env_id,
                                   worker_pid=cli.worker_pid, session_id=cli.session_id)
        elif cli.action == "recover":
            payload = recover_queue(cli.system_data, env_id=cli.env_id, force=cli.force)
        elif cli.action == "ack":
            payload = acknowledge(
                cli.system_data, cli.request_id, result=cli.result, env_id=cli.env_id,
                ls_registered=cli.ls_registered, ls_registration_id=cli.ls_registration_id,
                ls_unregistered=cli.ls_unregistered, ls_unregistration_id=cli.ls_unregistration_id,
                icon_refreshed=cli.icon_refreshed, stage=cli.stage, error=cli.error,
            )
        else:
            raise SystemIpaError(f"unsupported action: {cli.action}", stage="preflight")
        print(json.dumps(payload, ensure_ascii=True))
        return 0
    except SystemIpaError as error:
        payload = {"ok": False, "stage": error.stage, "error": str(error)}
        print(json.dumps(payload, ensure_ascii=True))
        print(f"system-ipa: [{error.stage}] {error}", file=sys.stderr)
        return error.code
    except (OSError, ValueError, RuntimeError) as error:
        payload = {"ok": False, "stage": "system-rejected", "error": str(error)}
        print(json.dumps(payload, ensure_ascii=True))
        print(f"system-ipa: [system-rejected] {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
