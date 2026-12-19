"""Capture the firmware-free WSApple execution baseline on Windows x64."""

import argparse
from datetime import datetime
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys

import darwin


WORKSPACE = Path(__file__).resolve().parents[1]
XPACI_TEST = "dynarmic_lse_atomics_ldapr_pauth_fjcvtzs_tls_and_cntvct"
# 7b3585b:wsm/tests/vm_and_dynarmic.rs. If the fixture changes, review the fault anew.
XPACI_FIXTURE = "d81d7409a3851bf94854aa2ed241d78c091b995c"
REQUIRED = {
    "execution": {
        "arithmetic_flags_and_widths", "all_load_store_sizes_and_precise_faults",
        "loops_respect_instruction_budget_and_resume",
        "fault_after_a_linked_loop_keeps_last_completed_iteration",
        "unsupported_word_is_reported_only_when_reached",
        "bsd_failure_and_success_across_traps",
        "guest_creates_a_port_and_round_trips_an_inline_message",
    },
    "vm_and_dynarmic": {
        "pinned_dynarmic_rejects_unsupported_interpreter_threshold",
        "dynarmic_reads_and_writes_reserved_device_pages",
        "three_backends_agree_on_registers_flags_memory_and_svc",
        "darwin_tagged_data_pointers_ignore_only_the_top_byte",
        "precise_pagezero_and_commpage_ro_write_faults_preserve_prior_stores",
        "vm_16k_split_shared_alias_icache_invalidation_and_cow",
        "dynarmic_honors_instruction_budget_with_code_and_data_in_one_page",
        "commpage_matches_xnu_layout_and_clock_advances_without_svc",
    },
    "xpaci": {XPACI_TEST},
}


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def tool(env, name):
    # Windows resolves the executable before applying subprocess's child PATH.
    path = shutil.which(name, path=env["PATH"])
    if not path:
        raise FileNotFoundError(f"{name} not found in the selected toolchain or PATH")
    return path


def environment(root):
    env = darwin.clean_environment()
    env["CARGO_TARGET_DIR"] = str(root / "wsm/target")
    env["CARGO_TERM_COLOR"] = "never"
    # Select the same cached toolchain as wsm/scripts/build.ps1 when available.
    caches = (root / ".cache", WORKSPACE / ".cache")
    for cache in caches:
        rust = cache / "wsm-probe/toolchain/bin"
        if (rust / "rustc.exe").is_file():
            env["PATH"] = str(rust) + os.pathsep + env["PATH"]
            break
    for cache in caches:
        home = cache / "wsm-phase3/cargo-home"
        if home.is_dir():
            env.setdefault("CARGO_HOME", str(home))
            break
    return env


def metadata(root, env):
    def read(*command):
        return subprocess.check_output(command, cwd=root, env=env, timeout=30, text=True,
                                       encoding="utf-8", errors="replace").strip()

    return {
        "timestamp": datetime.now().astimezone().isoformat(timespec="seconds"),
        "runtime_commit": read("git", "rev-parse", "HEAD"),
        "runtime_dirty": bool(read("git", "status", "--porcelain")),
        "vm_test_blob": read("git", "hash-object", "wsm/tests/vm_and_dynarmic.rs"),
        "runner_sha256": {name: digest(WORKSPACE / name) for name in
                          ("integration/darwin.py", "integration/phase0.py", "test.ps1")},
        "host": platform.platform(),
        "machine": platform.machine(),
        "python": platform.python_version(),
        "pwsh": read("pwsh", "--version"),
        "zig": read(root / "iNT/.venv/Lib/site-packages/ziglang/zig.exe", "version"),
        "rustc": read(tool(env, "rustc"), "--version"),
        "cargo": read(tool(env, "cargo"), "--version"),
        "msvc": env.get("VCTOOLSVERSION"),
        "launcher_sha256": digest(root / "wsapple.ps1"),
        "sources_lock_sha256": digest(root / "tools/wsm/sources.lock"),
        "probe_sha256": hashlib.sha256(darwin.executable()).hexdigest(),
    }


def demo_result(result):
    output = result.stdout.decode(errors="replace")
    match = re.fullmatch(
        r"Windows x64 Baseline JIT & x86sim/dynarmic match interpreter\. "
        r"task_self=0x([0-9a-fA-F]{1,8}), write=22, exit=0\nHello from WSM arm64!\n", output)
    passed = (result.returncode == 0 and not result.stderr and match is not None
              and 0 < int(match[1], 16) < 0xffffffff)
    return dict(passed=passed, exit=result.returncode, stdout=output,
                stderr=result.stderr.decode(errors="replace"))


def classify(test, code, text, vm_test_blob):
    """Do not classify build errors, empty filters or a different trap as XPACI."""
    results = re.findall(r"^test (\S+) \.\.\. (ok|FAILED|ignored)\b", text, re.MULTILINE)
    passed = [name for name, status in results if status == "ok"]
    failed = [name for name, status in results if status == "FAILED"]
    row = dict(exit=code, passed=passed, failed=failed,
               skipped=[name for name, status in results if status == "ignored"])
    row["missing"] = sorted(REQUIRED[test].difference(name for name, _ in results))
    summary = f"test result: ok. {len(passed)} passed; 0 failed; 0 ignored; 0 measured;"
    if test != "xpaci":
        # Only the single test that is rerun separately may be filtered out.
        summary += f" {int(test == 'vm_and_dynarmic')} filtered out;"
    if code == 0 and not row["missing"] and not failed and not row["skipped"] and summary in text:
        return dict(row, status="passed")
    if (test == "xpaci" and vm_test_blob == XPACI_FIXTURE and code == 101
            and results == [(XPACI_TEST, "FAILED")]
            and "test result: FAILED. 0 passed; 1 failed; 0 ignored;" in text
            and "left: UndefinedInsn { pc: 4295229448, code: 0 }" in text
            and "right: Svc(128)" in text):
        return dict(row, status="known_failure", diagnostic="XPACI at PC 0x100040008: UndefinedInsn")
    return dict(row, status="failed")


def rust_tests(root, env, out, vm_test_blob):
    for key, binary, extra in (
        ("execution", "execution", []),
        ("vm_and_dynarmic", "vm_and_dynarmic", ["--skip", XPACI_TEST]),
        ("xpaci", "vm_and_dynarmic", ["--exact", XPACI_TEST]),
    ):
        cmd = [tool(env, "cargo"), "test", "--locked", "--release", "-p", "wsm", "--test", binary,
               "--", "--test-threads=1", *extra]
        log = out / (key + ".log")
        with log.open("wb") as stream:
            result = subprocess.run(cmd, env=env, cwd=root / "wsm", timeout=1200,
                                    stdout=stream, stderr=subprocess.STDOUT)
        row = classify(key, result.returncode, log.read_text(encoding="utf-8", errors="replace"),
                       vm_test_blob)
        print(f"{key}: {row['status']} ({len(row['passed'])} passed, {len(row['failed'])} failed)")
        yield key, row


def verdict(rows, demo, tests):
    if (len(rows) != 8 or not all(row["passed"] for row in rows) or not demo["passed"]
            or set(tests) != set(REQUIRED)
            or any(tests[key]["status"] != "passed" for key in REQUIRED if key != "xpaci")):
        return "failed", 1
    if tests["xpaci"]["status"] == "known_failure":
        return "known_failure", 2
    if tests["xpaci"]["status"] == "passed":
        return "passed", 0
    return "failed", 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    root = parser.parse_args().root.resolve()
    out = WORKSPACE / ".cache/phase0" / datetime.now().strftime("%Y%m%d-%H%M%S-%f")
    out.mkdir(parents=True)
    path = out / "report.json"
    report = {"status": "incomplete"}
    path.write_text(json.dumps(report), encoding="utf-8")
    try:
        if sys.platform != "win32" or platform.machine().upper() != "AMD64":
            raise RuntimeError("Phase 0 requires Windows x64. ARM64 cross-linking is not a runtime test.")
        env = environment(root)
        ios = root / "iNT/build/iuwp.exe"
        mac = root / "wsm/target/release/wsm.exe"
        baseline = report["baseline"] = metadata(root, env)
        # Cargo can relink wsm.exe. Fingerprint and exercise the resulting hosts together.
        tests = report["rust"] = {}
        for name, result in rust_tests(root, env, out, baseline["vm_test_blob"]):
            tests[name] = result
        baseline["binaries_sha256"] = {p.relative_to(root).as_posix(): digest(p) for p in (ios, mac)}
        rows = report["shared"] = list(darwin.run_matrix(ios, mac, root / "wsapple.ps1"))
        for row in rows:
            if not row["passed"]:
                print(row, file=sys.stderr)
        print(f"Shared: {sum(row['passed'] for row in rows)}/8 passed")
        demo = report["demo"] = demo_result(subprocess.run(
            [mac], cwd=root, env=env, capture_output=True, timeout=60))
        print(f"WSM three-engine demo: {'passed' if demo['passed'] else 'failed'}")
        report["status"], code = verdict(rows, demo, tests)
        return code
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        report["error"] = str(error)
        print(error, file=sys.stderr)
        return 1
    finally:
        path.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        print(f"Phase 0: {report['status']} - {path}")


if __name__ == "__main__":
    sys.exit(main())
