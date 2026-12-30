# SPDX-License-Identifier: GPL-3.0-or-later
"""Phase 5A A2/D2 latency marker parser and G1-G3 acceptance matrix runner.

Rules enforced by design:
- GPU probe clears, static welcome frames, and queued input without verified
  guest response NEVER satisfy ``operable = True``.
- Runs with scaled clocks (``bootClockDivisor != 1``) are never mixed with
  normal-clock (``bootClockDivisor == 1``) runs, and never qualify for
  normal-clock acceptance.
- Best metrics from different runs are NEVER cherry-picked into one passing
  result; every run must pass as a complete single run, and mode aggregates
  report worst-case (max) timings.
- Clean cold-boot timings and with-pending-IPA timings (F3) are reported in
  separate sections, as are GPU zero-upload vs interactive operability (D2).
"""
from __future__ import annotations

import argparse
from datetime import datetime, timezone
import json
from pathlib import Path
import platform
import re
import subprocess
import sys
from typing import Any, Iterable, Mapping, Sequence


BOOT_MODES = ("manual", "skip-setup", "reuse-data")
REQUIRED_APPS = (
    "Preferences",
    "MobilePhone",
    "Safari",
    "Photos",
    "Notes",
    "Calculator",
    "FileManager",
    "交路查询",
)
APP_STATUSES = ("pass", "partial", "fail", "pending")
PENDING_IPA_STATES = ("clean-cold-boot", "with-pending-ipa", "unknown")

_STAMP = r"pid=(\d+) version=(\d+) token=(\d+) surface=(\d+)"
_CLOCK_RE = re.compile(r"\bboot-clock divisor=(\d+)\b")
_WIN_START_RE = re.compile(r"\bboot-window-start tick=(\d+)\b")
_GPU_PROBE_RE = re.compile(r"\bboot-gpu-probe clear=([01]) elapsed_ms=(\d+)\b")
_ADAPTER_RE = re.compile(r"\bsystem-gpu adapter=(.+?) luid=([0-9a-f]+) scanout=([01])\b")
_PANEL_RE = re.compile(r"\bsystem-panel " + _STAMP + r" size=(\d+)x(\d+) sequence=(\d+)\b")
_GPU_PAINTED_RE = re.compile(
    r"\bsystem-gpu painted pid=(\d+) sequence=(\d+) surface=(\d+) "
    r"luid=([0-9a-f]+) backend=(dcomp|d3d12) upload=(\d+)\b"
)
_SCANOUT_RE = re.compile(r"\bwindow-scanout " + _STAMP + r" sequence=(\d+) tick=(\d+)\b")
_SYSTEM_PAINT_RE = re.compile(r"\bsystem-paint " + _STAMP + r" size=(\d+)x(\d+) sequence=(\d+)\b")
_HID_CONTACT_RE = re.compile(r"\bwindow-hid contact phase=([1-4]) interval-ms=(\d+) lag-ms=(\d+)\b")
_HID_SWIPE_RE = re.compile(r"\bwindow-hid swipe-up sequence=(\d+)\b")
_SHUTDOWN_RE = re.compile(r"\bboot-shutdown reason=([A-Za-z0-9_-]+) exit=(-?\d+)\b")

_STATUS_RANK = {"fail": 3, "partial": 2, "pending": 1, "pass": 0}


def _finite_number(value: Any) -> float | None:
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        return None
    val = float(value)
    if val != val or val in (float("inf"), float("-inf")):
        return None
    return val


def _max_or_none(values: Iterable[float | int | None]) -> float | None:
    nums = [float(v) for v in values if _finite_number(v) is not None]
    return max(nums) if nums else None


def parse_latency_markers(
    lines: Iterable[str],
    *,
    monotonic_timing: Mapping[str, Any] | None = None,
    settings_round_trip: Mapping[str, Any] | None = None,
    window_swipes: Sequence[Mapping[str, Any]] | None = None,
    first_boot_readiness: Mapping[str, Any] | None = None,
    panel_output: Mapping[str, Any] | None = None,
    window_paint: Mapping[str, Any] | None = None,
    require_zero_upload: bool = False,
) -> dict[str, Any]:
    """Parse real host tick/monotonic/HID markers and compute strict D2 operability.

    Keep window-relative log deltas separate from request-relative timings.
    """
    clock_divisor: int | None = None
    window_start_tick: int | None = None
    gpu_probe: dict[str, Any] | None = None
    adapter: dict[str, Any] | None = None
    panel_frame: dict[str, Any] | None = None
    system_paint: dict[str, Any] | None = None
    pending_paint = None
    matched_scanout: dict[str, Any] | None = None
    first_scanout_tick: int | None = None
    hid_contacts: list[dict[str, int]] = []
    hid_swipes: list[int] = []
    shutdown: dict[str, Any] | None = None
    after_input_scanout_seq: int | None = None
    saw_input = False

    for raw in lines:
        line = raw.rstrip("\r\n")
        if m := _CLOCK_RE.search(line):
            clock_divisor = int(m[1])
        if m := _WIN_START_RE.search(line):
            if window_start_tick is None:
                window_start_tick = int(m[1])
        if m := _GPU_PROBE_RE.search(line):
            gpu_probe = {"clearOk": m[1] == "1", "elapsedMs": int(m[2])}
        if m := _ADAPTER_RE.search(line):
            adapter = {"name": m[1], "luid": m[2], "scanout": m[3] == "1"}
        if m := _PANEL_RE.search(line):
            if panel_frame is None:
                panel_frame = {
                    "pid": int(m[1]),
                    "version": int(m[2]),
                    "token": int(m[3]),
                    "surface": int(m[4]),
                    "width": int(m[5]),
                    "height": int(m[6]),
                    "sequence": int(m[7]),
                }
        if m := _GPU_PAINTED_RE.search(line):
            pending_paint = {
                "pid": int(m[1]),
                "sequence": int(m[2]),
                "surface": int(m[3]),
                "luid": m[4],
                "backend": m[5],
                "uploadBytes": int(m[6]),
            }
        if m := _SYSTEM_PAINT_RE.search(line):
            if system_paint is None:
                system_paint = {
                    "pid": int(m[1]),
                    "version": int(m[2]),
                    "token": int(m[3]),
                    "surface": int(m[4]),
                    "width": int(m[5]),
                    "height": int(m[6]),
                    "sequence": int(m[7]),
                }
        if m := _HID_CONTACT_RE.search(line):
            saw_input = True
            hid_contacts.append(
                {"phase": int(m[1]), "intervalMs": int(m[2]), "lagMs": int(m[3])}
            )
        if m := _HID_SWIPE_RE.search(line):
            saw_input = True
            hid_swipes.append(int(m[1]))
        if m := _SCANOUT_RE.search(line):
            seq = int(m[5])
            tick = int(m[6])
            if first_scanout_tick is None:
                first_scanout_tick = tick
            # The desktop emits one GPU marker immediately before its scanout.
            # Never carry an unmatched paint into a later surface or process.
            paint, pending_paint = pending_paint, None
            if (saw_input and matched_scanout and seq > matched_scanout["sequence"]
                    and int(m[1]) == matched_scanout["pid"] and int(m[2]) == matched_scanout["version"]):
                if after_input_scanout_seq is None:
                    after_input_scanout_seq = seq
            if matched_scanout is None and panel_frame is not None:
                stamp = (int(m[1]), int(m[2]), int(m[3]), int(m[4]), seq)
                expected = (
                    panel_frame["pid"],
                    panel_frame["version"],
                    panel_frame["token"],
                    panel_frame["surface"],
                    panel_frame["sequence"],
                )
                if stamp == expected:
                    gpu_match = None
                    if (adapter and adapter["scanout"] and paint and paint["luid"] == adapter["luid"]
                            and (paint["pid"], paint["sequence"], paint["surface"]) == (stamp[0], seq, stamp[3])):
                        gpu_match = paint
                    elapsed_ms = (
                        tick - window_start_tick
                        if window_start_tick is not None and tick >= window_start_tick
                        else None
                    )
                    matched_scanout = {
                        "pid": stamp[0],
                        "version": stamp[1],
                        "token": stamp[2],
                        "surface": stamp[3],
                        "sequence": seq,
                        "tick": tick,
                        "elapsedMs": elapsed_ms,
                        "gpuPaint": gpu_match,
                    }
        if m := _SHUTDOWN_RE.search(line):
            shutdown = {"reason": m[1], "exitCode": int(m[2])}

    gpu_zero_upload = bool(
        matched_scanout is not None
        and matched_scanout.get("gpuPaint") is not None
        and matched_scanout["gpuPaint"]["uploadBytes"] == 0
        and adapter is not None
        and adapter["scanout"]
    )
    real_window_paint = bool(
        (matched_scanout is not None)
        or (system_paint is not None and first_scanout_tick is not None)
        or bool((window_paint or {}).get("verified"))
    )

    first_paint_tick_ms: float | None = None
    if matched_scanout is not None and matched_scanout.get("elapsedMs") is not None:
        first_paint_tick_ms = float(matched_scanout["elapsedMs"])
    elif window_start_tick is not None and first_scanout_tick is not None and first_scanout_tick >= window_start_tick:
        first_paint_tick_ms = float(first_scanout_tick - window_start_tick)

    mono = monotonic_timing or {}
    mono_window_paint_ms = _finite_number(mono.get("firstWindowPaintMs"))
    mono_first_input_ms = _finite_number(mono.get("firstInputMs"))
    mono_guest_response_ms = _finite_number(mono.get("firstGuestResponseMs"))

    input_observed = bool(
        hid_contacts
        or hid_swipes
        or (window_swipes and len(window_swipes) > 0)
        or (mono_first_input_ms is not None and mono_first_input_ms >= 0)
    )

    rt = settings_round_trip or {}
    round_trip_verified = bool(rt.get("roundTripVerified"))
    # Animation can continue after an input is queued. Keep the next scanout
    # as a diagnostic only, independent of the guest's response to that input.
    guest_response_observed = bool(
        round_trip_verified
        or (first_boot_readiness or {}).get("setupLifecycle", {}).get("postSwipeReactivated")
        or (mono_first_input_ms is not None and mono_guest_response_ms is not None
            and 0 <= mono_first_input_ms <= mono_guest_response_ms)
    )

    screen_state = (first_boot_readiness or {}).get("screenState")
    static_welcome_only = bool(
        real_window_paint and not input_observed and not guest_response_observed
    )
    queued_input_only = bool(input_observed and not guest_response_observed)
    gpu_probe_only = bool(gpu_probe is not None and not real_window_paint)
    non_uniform_rgb = bool((panel_output or {}).get("nonUniformRGB", False))

    reasons: list[str] = []
    if not real_window_paint:
        reasons.append("gpu-probe-only" if gpu_probe_only else "no-window-paint")
    if require_zero_upload and not gpu_zero_upload:
        reasons.append("no-zero-upload-gpu-paint")
    if not input_observed:
        reasons.append(
            "static-welcome-only" if screen_state in ("welcome", "cover-sheet", "welcome-coversheet", "first-boot")
            else "no-input-observed"
        )
    elif not guest_response_observed:
        reasons.append("queued-input-without-guest-response")

    operable = bool(
        real_window_paint
        and input_observed
        and guest_response_observed
        and (not require_zero_upload or gpu_zero_upload)
    )

    # First paint prefers real monotonic measurement when available, else host tick delta.
    first_paint_ms = mono_window_paint_ms if mono_window_paint_ms is not None else first_paint_tick_ms

    return {
        "clockSource": mono.get("windowClockSource", "monotonic_ns") if mono_window_paint_ms is not None else "GetTickCount64",
        "bootClockDivisor": clock_divisor,
        "windowStartTick": window_start_tick,
        "gpuProbe": gpu_probe,
        "gpuProbeOnly": gpu_probe_only,
        "adapter": adapter,
        "panelFrame": panel_frame,
        "systemPaint": system_paint,
        "matchedScanout": matched_scanout,
        "gpuZeroUpload": gpu_zero_upload,
        "realWindowPaint": real_window_paint,
        "nonUniformRGB": non_uniform_rgb,
        "staticWelcomeOnly": static_welcome_only,
        "inputObserved": input_observed,
        "hidContactCount": len(hid_contacts),
        "hidSwipeCount": len(hid_swipes),
        "queuedInputOnly": queued_input_only,
        "guestResponseObserved": guest_response_observed,
        "afterInputScanoutSequence": after_input_scanout_seq,
        "roundTripVerified": round_trip_verified,
        "firstWindowPaintTickMs": first_paint_tick_ms,
        "firstWindowPaintMonotonicMs": mono_window_paint_ms,
        "firstWindowPaintMs": first_paint_ms,
        "firstInputMs": mono_first_input_ms,
        "firstGuestResponseMs": mono_guest_response_ms,
        "shutdown": shutdown,
        "operable": operable,
        "nonOperableReasons": reasons,
    }


def _read_json(path: Path) -> dict[str, Any] | None:
    if not path.is_file():
        return None
    return json.loads(path.read_text(encoding="utf-8"))


def _infer_boot_mode(report: Mapping[str, Any], explicit: str | None) -> str:
    if explicit is not None:
        if explicit not in BOOT_MODES:
            raise ValueError(f"Unsupported boot mode: {explicit!r}")
        return explicit
    recorded = report.get("bootMode")
    if recorded in BOOT_MODES:
        return str(recorded)
    if report.get("preparedSkipSetup"):
        return "skip-setup"
    return "unknown"


def _infer_data_volume_state(report: Mapping[str, Any], boot_mode: str) -> str:
    if boot_mode == "reuse-data":
        return "reused"
    if report.get("preparedHomePrefs"):
        return "fresh-diagnostic-home-prefs"
    if report.get("preparedSkipSetup") or boot_mode == "skip-setup":
        return "fresh-skip-setup"
    if boot_mode == "manual":
        return "fresh-manual"
    return "fresh-unknown"


def _derive_app_statuses(
    report: Mapping[str, Any],
    overrides: Mapping[str, str] | None = None,
) -> dict[str, str]:
    statuses = {app: "pending" for app in REQUIRED_APPS}
    rt = report.get("settingsRoundTrip") or {}
    if rt.get("roundTripVerified"):
        statuses["Preferences"] = "pass"
    elif rt.get("launched") or rt.get("firstFrameSynced") or rt.get("watchdogDetected"):
        statuses["Preferences"] = "fail" if rt.get("watchdogDetected") else "partial"
    if overrides:
        for app, status in overrides.items():
            if app not in statuses:
                raise ValueError(f"Unknown app in matrix: {app!r}")
            if status not in APP_STATUSES:
                raise ValueError(f"Invalid app status {status!r} for {app}")
            statuses[app] = status
    return statuses


def _normalize_exit(report: Mapping[str, Any]) -> dict[str, Any]:
    ec = report.get("exitClassification")
    if isinstance(ec, Mapping) and "category" in ec:
        return {
            "category": str(ec["category"]),
            "clean": bool(ec.get("clean")),
            "exitCode": ec.get("exitCode", report.get("runtimeExitCode")),
            "source": ec.get("source"),
        }
    code = report.get("runtimeExitCode")
    if report.get("timedOut"):
        return {"category": "collector-timeout", "clean": False, "exitCode": code, "source": "collector"}
    if code == 0:
        return {"category": "clean-exit", "clean": True, "exitCode": 0, "source": "exit-code"}
    return {"category": "unknown", "clean": False, "exitCode": code, "source": "none"}


def _non_negative_int(value: Any) -> int | None:
    if isinstance(value, bool) or not isinstance(value, int) or value < 0:
        return None
    return value


def _infer_pending_ipa_state(report: Mapping[str, Any], explicit: str | None) -> str:
    if explicit is not None:
        if explicit not in PENDING_IPA_STATES:
            raise ValueError(f"Invalid pending_ipa_state: {explicit!r}")
        return explicit
    ipa_queue = report.get("ipaQueue")
    if isinstance(ipa_queue, Mapping):
        has_pending = ipa_queue.get("hasPendingIpa")
        pending_install = _non_negative_int(ipa_queue.get("pendingInstallCount"))
        pending_uninstall = _non_negative_int(ipa_queue.get("pendingUninstallCount"))
        if has_pending is True:
            return "with-pending-ipa"
        if (pending_install is not None and pending_install > 0) or (
            pending_uninstall is not None and pending_uninstall > 0
        ):
            return "with-pending-ipa"
        if has_pending is False:
            return "clean-cold-boot"
    return "unknown"


def _summarize_ipa_queue(report: Mapping[str, Any]) -> dict[str, Any] | None:
    ipa_queue = report.get("ipaQueue")
    if not isinstance(ipa_queue, Mapping):
        return None
    install_count = _non_negative_int(ipa_queue.get("pendingInstallCount")) or 0
    uninstall_count = _non_negative_int(ipa_queue.get("pendingUninstallCount")) or 0
    return {
        "present": bool(ipa_queue.get("present")),
        "envId": ipa_queue.get("envId"),
        "pendingInstallCount": install_count,
        "pendingUninstallCount": uninstall_count,
        "hasPendingIpa": bool(ipa_queue.get("hasPendingIpa")) or (install_count + uninstall_count > 0),
    }


def _launch_services(report: Mapping[str, Any]) -> dict[str, Any]:
    """Keep verified lsd attempts separate. A rename alone cannot prove a reply."""
    service = (report.get("services") or {}).get("com.apple.lsd") or {}
    attempts = []
    for attempt in service.get("attempts", []):
        if not attempt.get("imageVerified"):
            continue
        scans = attempt.get("bundleScans") or {}
        renames = attempt.get("cacheRenameLines") or {}
        attempts.append({
            "pid": attempt["pid"],
            "appOpens": (scans.get("Applications") or attempt.get("applicationScan") or {}).get("distinctInfoPlists", 0),
            "extensionKitOpens": scans.get("System/Library/ExtensionKit/Extensions", {}).get("distinctInfoPlists", 0),
            "systemDataOnlyRenameLine": renames.get("systemDataOnly"),
            "mainRenameLine": renames.get("main"),
        })
    # Preserve the summary fields only when the worker is unambiguous.
    return {
        "attempts": attempts,
        "appOpens": attempts[0]["appOpens"] if len(attempts) == 1 else None,
        "storeRenamed": attempts[0]["mainRenameLine"] is not None if len(attempts) == 1 else None,
    }


def load_run_record(
    folder: Path,
    *,
    boot_mode: str | None = None,
    pending_ipa_state: str | None = None,
    app_statuses: Mapping[str, str] | None = None,
    root_hash: str | None = None,
    max_paint_ms: float = 180_000.0,
) -> dict[str, Any]:
    """Load one evidence directory into a strict, non-merged run record."""
    if pending_ipa_state is not None and pending_ipa_state not in PENDING_IPA_STATES:
        raise ValueError(f"Invalid pending_ipa_state: {pending_ipa_state!r}")
    report = _read_json(folder / "phase5a.json")
    if report is None:
        raise FileNotFoundError(f"Missing phase5a.json in {folder}")
    resolved_pending_ipa_state = _infer_pending_ipa_state(report, pending_ipa_state)
    ipa_queue_summary = _summarize_ipa_queue(report)
    regression = _read_json(folder / "regression.json") or {}

    stderr_path = folder / "startup.stderr.log"
    if stderr_path.is_file():
        with stderr_path.open("r", encoding="utf-8", errors="replace") as stream:
            markers = parse_latency_markers(
                stream,
                monotonic_timing=report.get("timing"),
                settings_round_trip=report.get("settingsRoundTrip"),
                window_swipes=report.get("windowSwipes"),
                first_boot_readiness=report.get("firstBootReadiness"),
                panel_output=report.get("panelOutput"),
                window_paint=report.get("windowPaint"),
            )
    else:
        markers = parse_latency_markers(
            (),
            monotonic_timing=report.get("timing"),
            settings_round_trip=report.get("settingsRoundTrip"),
            window_swipes=report.get("windowSwipes"),
            first_boot_readiness=report.get("firstBootReadiness"),
            panel_output=report.get("panelOutput"),
            window_paint=report.get("windowPaint"),
        )

    mode = _infer_boot_mode(report, boot_mode)
    divisor = int(report.get("bootClockDivisor", markers.get("bootClockDivisor") or 1))
    exit_info = _normalize_exit(report)
    paint_ms = markers["firstWindowPaintMs"]
    within_budget = (
        paint_ms is not None and 0.0 <= paint_ms < max_paint_ms
    )

    mono_raw = report.get("timing") or {}
    timings = {
        "prepMs": _finite_number(mono_raw.get("prepMs")),
        "guestRunMs": _finite_number(mono_raw.get("guestRunMs")),
        "verifyMs": _finite_number(mono_raw.get("verifyMs")),
        "totalMs": _finite_number(mono_raw.get("totalMs")),
        "firstWindowPaintMs": paint_ms,
        "firstWindowPaintTickMs": markers["firstWindowPaintTickMs"],
        "firstWindowPaintMonotonicMs": markers["firstWindowPaintMonotonicMs"],
        "firstInputMs": markers["firstInputMs"],
        "firstGuestResponseMs": markers["firstGuestResponseMs"],
    }

    scanout = markers["matchedScanout"] or {}
    gpu_paint = scanout.get("gpuPaint") or {}
    same_frame = bool(scanout) and all(
        (report.get(field) or {}).get(key) == scanout[key]
        for field in ("panelOutput", "windowPaint")
        for key in ("pid", "version", "token", "surface", "sequence")
    )
    graphics_ok = bool(markers["gpuZeroUpload"] and same_frame)
    panel_verified = bool((report.get("panelOutput") or {}).get("verified"))
    window_verified = bool((report.get("windowPaint") or {}).get("verified"))
    normal_clock = divisor == 1 and markers["bootClockDivisor"] == 1
    # Sparse diagnostics intentionally omit per-call identity and input evidence.
    evidence_mode = report.get("evidenceMode", "trace")
    admissible = evidence_mode == "trace"
    single_run_graphics_pass = bool(admissible and within_budget and graphics_ok and panel_verified
                                    and window_verified and exit_info["clean"])
    # The raw log delta starts at window creation. Only request-relative timestamps
    # can certify the complete interval through the first guest response.
    paint, contact, response = (timings["firstWindowPaintMonotonicMs"], timings["firstInputMs"],
                                timings["firstGuestResponseMs"])
    response_in_budget = (paint is not None and contact is not None and response is not None
                          and 0 <= paint <= contact <= response < max_paint_ms)
    disabled_jobs = report.get("disabledJobs") or {}
    profile = report.get("serviceProfile", "full")
    full_policy = profile == "full" and not (disabled_jobs or report.get("disableMissingJobs") or report.get("preparedHomePrefs"))
    action = mono_raw.get("action")
    expected_action = "setup-swipe" if mode == "manual" else "settings-to-home"
    single_run_operable_pass = bool(single_run_graphics_pass and markers["operable"] and normal_clock
                                    and response_in_budget and full_policy and mode in BOOT_MODES
                                    and (action is None or action == expected_action))

    return {
        "runId": folder.name,
        "folder": str(folder),
        "bootMode": mode,
        "serviceProfile": profile,
        "pendingIpaState": resolved_pending_ipa_state,
        "ipaQueue": ipa_queue_summary,
        "clockDivisor": divisor,
        "normalClock": normal_clock,
        "network": report.get("network", "unknown"),
        "processLimit": report.get("bootProcessLimit"),
        "dataVolumeState": _infer_data_volume_state(report, mode),
        "preparedHomePrefs": bool(report.get("preparedHomePrefs")),
        "preparedSkipSetup": bool(report.get("preparedSkipSetup")),
        "disabledJobsCount": len(disabled_jobs) if isinstance(disabled_jobs, Mapping) else 0,
        "display": report.get("display"),
        "window": bool(report.get("window")),
        "hostModelLabel": report.get("hostModelLabel"),
        "guestModelLabel": report.get("guestModelLabel"),
        "rootHash": root_hash or regression.get("rootHash"),
        "hostSha256": report.get("hostSha256"),
        "bridgeSha256": report.get("bridgeSha256"),
        "sessiondSha256": report.get("sessiondSha256"),
        "runtimeExitCode": report.get("runtimeExitCode"),
        "exitClassification": exit_info,
        "requiredImages": regression.get("requiredImages") or {},
        "requiredCrashes": regression.get("requiredCrashes") or [],
        "gpuProbe": markers["gpuProbe"],
        "gpuProbeOnly": markers["gpuProbeOnly"],
        "gpuBackend": gpu_paint.get("backend") if same_frame else None,
        "timedAction": action,
        "gpuZeroUpload": graphics_ok,
        "panelVerified": panel_verified,
        "windowPaintVerified": window_verified,
        "evidenceMode": evidence_mode,
        "operable": admissible and bool(markers["operable"]),
        "nonOperableReasons": [*markers["nonOperableReasons"], *([] if admissible else ["diagnostic-evidence"])],
        "staticWelcomeOnly": markers["staticWelcomeOnly"],
        "queuedInputOnly": markers["queuedInputOnly"],
        "inputObserved": markers["inputObserved"],
        "guestResponseObserved": markers["guestResponseObserved"],
        "clockSource": markers["clockSource"],
        "timings": timings,
        "withinBudget": within_budget,
        "responseWithinBudget": response_in_budget,
        "singleRunGraphicsPass": single_run_graphics_pass,
        "singleRunPass": single_run_operable_pass,
        "launchServices": _launch_services(report),
        "appStatuses": _derive_app_statuses(report, app_statuses),
        "rawRegressionWithinBudget": regression.get("withinBudget"),
    }


def _aggregate_app_matrix(runs: Sequence[Mapping[str, Any]]) -> dict[str, dict[str, Any]]:
    matrix: dict[str, dict[str, Any]] = {}
    for app in REQUIRED_APPS:
        per_mode: dict[str, str] = {}
        all_statuses: list[str] = []
        for mode in BOOT_MODES:
            mode_runs = [r for r in runs if r["bootMode"] == mode]
            if not mode_runs:
                per_mode[mode] = "pending"
                continue
            vals = [r["appStatuses"].get(app, "pending") for r in mode_runs]
            all_statuses.extend(vals)
            # Never cherry-pick a single pass over fail/partial/pending.
            if all(v == "pass" for v in vals):
                per_mode[mode] = "pass"
            else:
                per_mode[mode] = max(vals, key=lambda s: _STATUS_RANK[s])
        if all_statuses and all(v == "pass" for v in all_statuses):
            overall = "pass"
        elif all_statuses:
            overall = max(all_statuses, key=lambda s: _STATUS_RANK[s])
        else:
            overall = "pending"
        matrix[app] = {"overall": overall, "byMode": per_mode}
    return matrix


def _timing_stats(runs: Sequence[Mapping[str, Any]]) -> dict[str, dict[str, Any]]:
    keys = (
        "prepMs",
        "guestRunMs",
        "verifyMs",
        "totalMs",
        "firstWindowPaintMs",
        "firstInputMs",
        "firstGuestResponseMs",
    )
    out: dict[str, dict[str, Any]] = {}
    for key in keys:
        raw = [r["timings"].get(key) for r in runs]
        present = [_finite_number(v) for v in raw if _finite_number(v) is not None]
        missing = len(raw) - len(present)
        out[key] = {
            "raw": raw,
            "missingCount": missing,
            "max": max(present) if present else None,
        }
    return out


def _detect_host_metadata() -> dict[str, str]:
    return {
        "os": platform.platform(),
        "machine": platform.machine(),
        "python": platform.python_version(),
    }


def _detect_git_commit() -> str | None:
    try:
        out = subprocess.check_output(
            ["git", "rev-parse", "--short", "HEAD"],
            text=True,
            stderr=subprocess.DEVNULL,
        ).strip()
        return out or None
    except (OSError, subprocess.SubprocessError):
        return None


def _summarize_bucket(runs: Sequence[Mapping[str, Any]]) -> dict[str, Any]:
    return {
        "runCount": len(runs),
        "runIds": [r["runId"] for r in runs],
        "pendingInstallTotal": sum(
            _non_negative_int((r.get("ipaQueue") or {}).get("pendingInstallCount")) or 0 for r in runs
        ),
        "pendingUninstallTotal": sum(
            _non_negative_int((r.get("ipaQueue") or {}).get("pendingUninstallCount")) or 0 for r in runs
        ),
        "worstCaseTimings": _timing_stats(runs),
        "singleRunPassCount": sum(1 for r in runs if r["singleRunPass"]),
        "operableCount": sum(1 for r in runs if r["operable"]),
        "gpuZeroUploadCount": sum(1 for r in runs if r["gpuZeroUpload"]),
    }


def aggregate_acceptance(
    runs: Sequence[Mapping[str, Any]],
    *,
    commit: str | None = None,
    host_metadata: Mapping[str, Any] | None = None,
    expected_repeats: int = 3,
    max_paint_ms: float = 180_000.0,
) -> dict[str, Any]:
    """Aggregate run records into a strict G1-G3 acceptance matrix.

    Raises ``ValueError`` when scaled-clock runs (divisor != 1) are mixed with
    normal-clock runs (divisor == 1), or when multiple distinct clock divisors
    are mixed together.
    """
    if not runs:
        raise ValueError("At least one run record is required")
    divisors = sorted({int(r["clockDivisor"]) for r in runs})
    if len(divisors) > 1:
        raise ValueError(
            f"Cannot mix clock divisors in one acceptance matrix: {divisors}. "
            "Keep normal-clock (divisor=1) and scaled-clock runs strictly separated."
        )
    divisor = divisors[0]
    normal_clock_eligible = divisor == 1 and all(r["normalClock"] for r in runs)

    # Guard against cross-run cherry-picking: a mode passes ONLY when every
    # repeat individually passes as one complete run.
    modes_summary: dict[str, dict[str, Any]] = {}
    for mode in BOOT_MODES:
        mode_runs = [r for r in runs if r["bootMode"] == mode]
        stats = _timing_stats(mode_runs)
        all_single_pass = bool(mode_runs) and all(bool(r["singleRunPass"]) for r in mode_runs)
        all_graphics_pass = bool(mode_runs) and all(bool(r["singleRunGraphicsPass"]) for r in mode_runs)
        enough_repeats = len(mode_runs) >= expected_repeats
        modes_summary[mode] = {
            "runCount": len(mode_runs),
            "expectedRepeats": expected_repeats,
            "enoughRepeats": enough_repeats,
            "singleRunPassCount": sum(1 for r in mode_runs if r["singleRunPass"]),
            "singleRunGraphicsPassCount": sum(1 for r in mode_runs if r["singleRunGraphicsPass"]),
            "worstCaseTimings": stats,
            "exitClassifications": [r["exitClassification"]["category"] for r in mode_runs],
            "passed": bool(normal_clock_eligible and enough_repeats and all_single_pass),
            "graphicsPassed": bool(enough_repeats and all_graphics_pass),
            "crossRunMergeRejected": True,
        }

    # Separate F3 buckets: clean cold boot vs with pending IPA.
    clean_runs = [r for r in runs if r.get("pendingIpaState") == "clean-cold-boot"]
    pending_ipa_runs = [r for r in runs if r.get("pendingIpaState") == "with-pending-ipa"]
    unknown_ipa_runs = [r for r in runs if r.get("pendingIpaState") == "unknown"]

    # Separate D2 buckets: GPU probe vs zero-upload paint vs interactive operability.
    gpu_probe_only = [r["runId"] for r in runs if r["gpuProbeOnly"]]
    gpu_zero_upload = [r["runId"] for r in runs if r["gpuZeroUpload"]]
    interactive_operable = [r["runId"] for r in runs if r["operable"]]

    # Check if someone attempted to combine partial successes across runs.
    any_paint = any(r["timings"]["firstWindowPaintMs"] is not None for r in runs)
    any_operable = any(r["operable"] for r in runs)
    any_clean_exit = any(r["exitClassification"]["clean"] for r in runs)
    any_single_pass = any(r["singleRunPass"] for r in runs)
    cherry_pick_warning = bool(any_paint and any_operable and any_clean_exit and not any_single_pass)

    overall_pass = bool(
        normal_clock_eligible
        and all(modes_summary[m]["passed"] for m in BOOT_MODES)
    )

    unclassified_runs = [r["runId"] for r in runs if r["bootMode"] not in BOOT_MODES]

    return {
        "schemaVersion": 1,
        "generatedAtUtc": datetime.now(timezone.utc).isoformat(),
        "commit": commit if commit is not None else _detect_git_commit(),
        "hostMetadata": dict(host_metadata) if host_metadata is not None else _detect_host_metadata(),
        "maxPaintMs": max_paint_ms,
        "expectedRepeats": expected_repeats,
        "clockDivisor": divisor,
        "clockDivisorsSeen": divisors,
        "normalClockAcceptanceEligible": normal_clock_eligible,
        "crossRunMergeForbidden": True,
        "cherryPickWarning": cherry_pick_warning,
        "overallAccepted": overall_pass,
        "provenance": {
            "rootHashes": sorted({r["rootHash"] for r in runs if r.get("rootHash")}),
            "hostSha256s": sorted({r["hostSha256"] for r in runs if r.get("hostSha256")}),
            "bridgeSha256s": sorted({r["bridgeSha256"] for r in runs if r.get("bridgeSha256")}),
            "sessiondSha256s": sorted({r["sessiondSha256"] for r in runs if r.get("sessiondSha256")}),
            "processLimits": sorted({r["processLimit"] for r in runs if r.get("processLimit") is not None}),
            "networkPolicies": sorted({str(r["network"]) for r in runs}),
            "dataVolumeStates": sorted({str(r["dataVolumeState"]) for r in runs}),
        },
        "bootModes": modes_summary,
        "unclassifiedBootModeRuns": unclassified_runs,
        "graphicsVsOperability": {
            "gpuProbeOnlyRuns": gpu_probe_only,
            "gpuZeroUploadVerifiedRuns": gpu_zero_upload,
            "interactiveOperableRuns": interactive_operable,
            "note": (
                "GPU probe clears and zero-upload window paints are tracked separately from "
                "interactive operability. Static welcome frames and queued input without "
                "verified guest response remain operable=False."
            ),
        },
        "coldBootComparison": {
            "cleanColdBoot": _summarize_bucket(clean_runs),
            "withPendingIpa": _summarize_bucket(pending_ipa_runs),
            "unknown": _summarize_bucket(unknown_ipa_runs),
        },
        "appsMatrix": _aggregate_app_matrix(runs),
        "runs": list(runs),
    }


def _fmt_ms(value: float | None) -> str:
    return "—" if value is None else f"{value:.3f} ms"


def render_markdown(summary: Mapping[str, Any]) -> str:
    """Render a concise Markdown acceptance report from ``aggregate_acceptance`` output."""
    lines: list[str] = [
        "# Phase 5A Boot Acceptance Matrix",
        "",
        f"- **Generated (UTC):** `{summary['generatedAtUtc']}`",
        f"- **Commit:** `{summary.get('commit') or 'unknown'}`",
        f"- **Host / OS:** `{summary['hostMetadata'].get('os', 'unknown')}` "
        f"(`{summary['hostMetadata'].get('machine', 'unknown')}`, Python `{summary['hostMetadata'].get('python', 'unknown')}`)",
        f"- **Clock divisor:** `{summary['clockDivisor']}` "
        f"(normal-clock acceptance eligible: `{summary['normalClockAcceptanceEligible']}`)",
        f"- **Overall accepted (all 3 modes × {summary['expectedRepeats']} repeats):** `{summary['overallAccepted']}`",
        f"- **Cross-run cherry-pick forbidden:** `{summary['crossRunMergeForbidden']}`",
    ]
    if summary.get("cherryPickWarning"):
        lines.append(
            "- **WARNING:** Separate runs contain paint, operability, and clean exit individually, "
            "but NO single run passed all criteria. Cross-run merging is rejected."
        )

    prov = summary["provenance"]
    lines.extend([
        "",
        "## Provenance",
        "",
        f"- Firmware root hash(es): {', '.join(f'`{h}`' for h in prov['rootHashes']) or '—'}",
        f"- Host SHA-256: {', '.join(f'`{h}`' for h in prov['hostSha256s']) or '—'}",
        f"- Bridge SHA-256: {', '.join(f'`{h}`' for h in prov['bridgeSha256s']) or '—'}",
        f"- Process limit(s): {', '.join(str(x) for x in prov['processLimits']) or '—'}",
        f"- Network policy: {', '.join(f'`{x}`' for x in prov['networkPolicies']) or '—'}",
        f"- Data volume state(s): {', '.join(f'`{x}`' for x in prov['dataVolumeStates']) or '—'}",
        "",
        "## Boot Modes (Worst-Case Across Repeats)",
        "",
        "| Boot mode | Runs / req | Single-run pass | Graphics pass | Worst first paint | Worst guest response | Exits | Accepted |",
        "| --- | ---: | ---: | ---: | ---: | ---: | --- | --- |",
    ])
    for mode in BOOT_MODES:
        entry = summary["bootModes"][mode]
        wt = entry["worstCaseTimings"]
        exits = ", ".join(entry["exitClassifications"]) or "—"
        lines.append(
            f"| `{mode}` | {entry['runCount']} / {entry['expectedRepeats']} "
            f"| {entry['singleRunPassCount']} | {entry['singleRunGraphicsPassCount']} "
            f"| {_fmt_ms(wt['firstWindowPaintMs']['max'])} "
            f"| {_fmt_ms(wt['firstGuestResponseMs']['max'])} "
            f"| {exits} | `{entry['passed']}` |"
        )

    if summary.get("unclassifiedBootModeRuns"):
        lines.append("")
        lines.append(
            "Unclassified boot-mode runs (not counted toward the 3 modes): "
            + ", ".join(f"`{rid}`" for rid in summary["unclassifiedBootModeRuns"])
        )

    gvo = summary["graphicsVsOperability"]
    lines.extend([
        "",
        "## D2: GPU Zero-Upload vs Interactive Operability",
        "",
        f"- **GPU probe only (NOT paint, NOT operable):** {', '.join(f'`{x}`' for x in gvo['gpuProbeOnlyRuns']) or '—'}",
        f"- **GPU zero-upload verified paint:** {', '.join(f'`{x}`' for x in gvo['gpuZeroUploadVerifiedRuns']) or '—'}",
        f"- **Interactive operable (`operable=True`):** {', '.join(f'`{x}`' for x in gvo['interactiveOperableRuns']) or '—'}",
        "",
        "## F3: Clean Cold Boot vs With Pending IPA",
        "",
        "| Category | Runs | Pending installs | Single-run pass | Operable | GPU zero-upload | Worst first paint | Worst total |",
        "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
    ])
    for label, key in (("Clean cold boot", "cleanColdBoot"), ("With pending IPA", "withPendingIpa"), ("Unknown", "unknown")):
        b = summary["coldBootComparison"][key]
        wt = b["worstCaseTimings"]
        lines.append(
            f"| {label} | {b['runCount']} | {b.get('pendingInstallTotal', 0)} | {b['singleRunPassCount']} | {b['operableCount']} "
            f"| {b['gpuZeroUploadCount']} | {_fmt_ms(wt['firstWindowPaintMs']['max'])} "
            f"| {_fmt_ms(wt['totalMs']['max'])} |"
        )

    lines.extend([
        "",
        "## 8-App Status Matrix",
        "",
        "| App | Overall | `manual` | `skip-setup` | `reuse-data` |",
        "| --- | --- | --- | --- | --- |",
    ])
    for app in REQUIRED_APPS:
        row = summary["appsMatrix"][app]
        bm = row["byMode"]
        lines.append(
            f"| {app} | `{row['overall']}` | `{bm['manual']}` | `{bm['skip-setup']}` | `{bm['reuse-data']}` |"
        )

    lines.extend([
        "",
        "## LaunchServices observations by verified worker",
        "",
        "| Run | PID | Applications plists | ExtensionKit plists | SystemDataOnly rename line | Main rename line |",
        "| --- | ---: | ---: | ---: | ---: | ---: |",
    ])
    for run in summary["runs"]:
        for attempt in run["launchServices"]["attempts"]:
            lines.append(
                f"| `{run['runId']}` | {attempt['pid']} | {attempt['appOpens']} | {attempt['extensionKitOpens']} "
                f"| {attempt['systemDataOnlyRenameLine'] or '—'} | {attempt['mainRenameLine'] or '—'} |"
            )

    lines.extend([
        "",
        "## Individual Runs",
        "",
        "| Run | Mode | IPA state | Div | Exit | First paint | Backend | GPU zero-upload | Operable | Timely response | Pass | Non-operable reasons |",
        "| --- | --- | --- | ---: | --- | ---: | --- | --- | --- | --- | --- | --- |",
    ])
    for run in summary["runs"]:
        reasons = ", ".join(run["nonOperableReasons"]) or "—"
        lines.append(
            f"| `{run['runId']}` | `{run['bootMode']}` | `{run['pendingIpaState']}` "
            f"| {run['clockDivisor']} | `{run['exitClassification']['category']}` "
            f"| {_fmt_ms(run['timings']['firstWindowPaintMs'])} "
            f"| {run['gpuBackend'] or '—'} | `{run['gpuZeroUpload']}` | `{run['operable']}` "
            f"| `{run['responseWithinBudget']}` | `{run['singleRunPass']}` | {reasons} |"
        )
    lines.append("")
    return "\n".join(lines)


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run", type=Path, action="append", default=[], help="evidence directory (repeatable)")
    parser.add_argument("--mode", choices=BOOT_MODES, help="explicit boot mode override for --run entries")
    parser.add_argument("--pending-ipa-state", choices=PENDING_IPA_STATES, default=None,
                        help="override F3 pending IPA state (defaults to auto-detection from phase5a.json)")
    parser.add_argument("--manifest", type=Path, help="JSON list of {path, bootMode?, pendingIpaState?, appStatuses?}")
    parser.add_argument("--expected-repeats", type=int, default=3)
    parser.add_argument("--max-paint-ms", type=float, default=180_000.0)
    parser.add_argument("--commit", help="git commit label override")
    parser.add_argument("--output-json", type=Path)
    parser.add_argument("--output-md", type=Path)
    args = parser.parse_args(argv)

    records: list[dict[str, Any]] = []
    if args.manifest:
        entries = json.loads(args.manifest.read_text(encoding="utf-8"))
        for entry in entries:
            records.append(
                load_run_record(
                    Path(entry["path"]),
                    boot_mode=entry.get("bootMode"),
                    pending_ipa_state=entry.get("pendingIpaState"),
                    app_statuses=entry.get("appStatuses"),
                    root_hash=entry.get("rootHash"),
                    max_paint_ms=args.max_paint_ms,
                )
            )
    for path in args.run:
        records.append(
            load_run_record(
                path,
                boot_mode=args.mode,
                pending_ipa_state=args.pending_ipa_state,
                max_paint_ms=args.max_paint_ms,
            )
        )
    if not records:
        parser.error("Specify at least one --run or --manifest")

    summary = aggregate_acceptance(
        records,
        commit=args.commit,
        expected_repeats=args.expected_repeats,
        max_paint_ms=args.max_paint_ms,
    )
    rendered_json = json.dumps(summary, indent=2, ensure_ascii=False) + "\n"
    rendered_md = render_markdown(summary)
    if args.output_json:
        args.output_json.write_text(rendered_json, encoding="utf-8")
    if args.output_md:
        args.output_md.write_text(rendered_md, encoding="utf-8")
    if not args.output_json and not args.output_md:
        sys.stdout.write(rendered_md)
    return 0 if summary["overallAccepted"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
