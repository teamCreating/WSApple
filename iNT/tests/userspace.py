"""Verify iOS userspace startup and SpringBoard's system notification exchange."""
import argparse
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
from uuid import UUID

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.ipa import default_host, upstream


def executable_uuids(path):
    """Read LC_UUID from each validated ARM64 slice of the supplied executable."""
    identifiers = []
    with path.open("rb") as image:
        for offset, size in upstream.check_executable(image, path.stat().st_size):
            end = offset + size
            count, = struct.unpack("<I", upstream.read_at(image, offset + 16, 4, end))
            offset += 32
            for _ in range(count):
                kind, length = struct.unpack("<II", upstream.read_at(image, offset, 8, end))
                if kind == 0x1B and length == 24:
                    identifiers.append(str(UUID(bytes=upstream.read_at(image, offset + 8, 16, end))))
                    break
                offset += length
    if not identifiers:
        raise ValueError(f"Missing LC_UUID in {path}")
    return identifiers


def startup_lines(trace, trace_dir):
    """Early jobs run serially. Read each suspended worker's own log at SIGCONT."""
    for line in trace.splitlines():
        yield line
        if trace_dir and (resume := re.search(r"kill\[37\] ([0-9a-f]+) 13 \d+ -> 0\b", line)):
            pid = int(resume[1], 16)
            with (trace_dir / f"{pid}.stderr.log").open(encoding="utf-8", errors="replace") as worker:
                yield from worker


def check_startup(trace, identifiers, trace_dir=None):
    milestones = [
        ("guest PID 1", r"getpid\[20\] -> 1\b"),
        ("firmware executable", r"stat64\[338\].* path=/sbin/launchd -> 0\b"),
        ("launchd identity", r"com\.apple\.xpc\.launchd\|.*hello, launchd UUID: (?i:" +
         "|".join(map(re.escape, identifiers)) + r")\b"),
        ("task bootstrap port", r"mig=3410 .* kr=0 -> 0\b"),
        ("system domain", r"com\.apple\.xpc\.launchd\|.*\(system\) <Notice>: created\b"),
        ("host special port", r"mig=413 .* kr=0 -> 0\b"),
        ("suspended fsck", r"posix_spawn\[244\].* path=/sbin/fsck .* pid=\d+ host-pid=\d+ suspended=1 -> 0\b"),
        ("child signing identity", r"csops\[169\] [0-9a-f]+ b .* -> 0\b"),
        ("fsck exit", r"exit\[1\] 0 -> 0\b"),
        ("mount phase", r"\(mount-phase-1\) <Notice>: Doing boot task"),
        ("suspended mount", r"posix_spawn\[244\].* path=/sbin/mount .* pid=\d+ host-pid=\d+ suspended=1 -> 0\b"),
        ("first mount exit", r"exit\[1\] 0 -> 0\b"),
        ("second mount phase", r"\(mount-phase-2\) <Notice>: Doing boot task"),
        ("mount image replacement", r"execve\[59\].* path=/System/Library/Filesystems/apfs\.fs/apfs_boot_util -> 0\b"),
        ("second mount exit", r"exit\[1\] 0 -> 0\b"),
        ("data volume initialization", r"\(init-with-data-volume\) <Notice>: Doing boot task"),
        ("Jetsam profile", r"open\[5\].* path=/System/Library/LaunchDaemons/com\.apple\.jetsamproperties\.[^. /]+\.plist -> [0-9a-f]+$"),
        ("FIPS process", r"posix_spawn\[244\].* path=/usr/libexec/cc_fips_test .* pid=\d+ host-pid=\d+ suspended=1 -> 0\b"),
        ("corecrypto self-test", r"FIPSPOST_USER .*all tests PASSED"),
        ("FIPS exit", r"exit\[1\] 0 -> 0\b"),
        ("directory cleanup", r"posix_spawn\[244\].* path=/usr/libexec/dirs_cleaner .*system-service-image-category=1 ipc=boot-copy port=[0-9a-f]+ task=\d+ pid=\d+ host-pid=\d+ suspended=1 -> 0\b"),
        ("cleaner exit", r"exit\[1\] 0 -> 0\b"),
        ("launchd configuration", r"open\[5\].* path=/System/Library/xpc/launchd\.plist -> [0-9a-f]+$"),
        ("shared memory entry", r"memory-entry=.*permission=400043 mig=4817 .* kr=0 -> 0\b"),
        ("registered entry spawn", r"posix_spawn\[244\].* path=/usr/libexec/launchd_cache_loader .*spawn-registered-memory=[0-9a-f]+ .*host-pid=\d+ suspended=1 -> 0\b"),
        ("child memory entry", r"registered-memory=[0-9a-f]+ length=[0-9a-f]+"),
        ("configuration signature", r"open\[5\].* path=/System/Library/xpc/launchd\.plist\.sig -> [0-9a-f]+$"),
        ("AMFI trust cache query", r"mig=2865 .* arg0=6 arg1=1 kr=0 -> 0\b"),
        ("detached signature verification", r"fcntl\[92\].* verified-detached=[1-9]\d* -> 0\b"),
        ("configuration loader exit", r"exit\[1\] 0 -> 0\b"),
        ("guest accounts", r"open_nocancel\[398\].* path=/etc/master\.passwd -> [0-9a-f]+$"),
        ("early boot completion", r"\(boot\) <Notice>: Early boot complete\. Continuing system boot\."),
        ("user domain", r"\(user/\d+\) <Notice>: created"),
        ("SpringBoard executable access", r"access\[33\].* 1 path=/System/Library/CoreServices/SpringBoard\.app/SpringBoard -> 0\b"),
        ("SpringBoard direct launch policy", r"\(user/\d+/com\.apple\.SpringBoard\) <Notice>: service will attempt to elide xpcproxy"),
        ("resource coalition", r"coalition\[458\] 1 .* -> 0\b"),
        ("logical write limit", r"coalition_ledger\[532\] 1 .* -> 0\b"),
        ("jetsam coalition", r"coalition\[458\] 1 .* -> 0\b"),
        ("coalition name", r"coalition_info\[459\] 2 .* -> 0\b"),
        ("system service proxy", r"posix_spawn\[244\].* path=/usr/libexec/xpcproxy .*system-service-image-category=3 ipc=boot-copy port=[0-9a-f]+ task=\d+ pid=\d+ host-pid=\d+ suspended=0 -> 0\b"),
        ("direct SpringBoard spawn request", r"posix_spawn\[244\].* path=/System/Library/CoreServices/SpringBoard\.app/SpringBoard spawn-attr="),
    ]
    lines = startup_lines(trace, trace_dir)
    skipped = False
    for label, pattern in milestones:
        match = re.compile(pattern)
        for line in lines:
            skipped |= "Skipping fsck on OS container" in line
            if match.search(line):
                break
        else:
            raise ValueError(f"Missing startup evidence for {label}")
        print(f"Observed {label}")
    if skipped:
        print("The guest skipped the OS container check.")


def require(trace, pattern, label, start=0, end=None):
    found = re.compile(pattern).search(trace, start, len(trace) if end is None else end)
    if not found:
        raise ValueError(f"Missing service evidence for {label}")
    return found


def check_exchange(root, client, daemon, client_pid, service_pid, launchd_task):
    """Match the delivered Mach messages and transferred names in all three tasks."""
    endpoint = "com.apple.system.notification_center"
    adopted = r"ipc=boot-adopt port=[0-9a-f]+ task=(\d+)\b"
    client_task = int(require(client, adopted, "SpringBoard bootstrap")[1])
    proxy = require(daemon, adopted, "service proxy bootstrap")
    service_task = int(proxy[1])
    if len({1, client_pid, service_pid}) != 3 or len({launchd_task, client_task, service_task}) != 3:
        raise ValueError("Expected three independent bootstrap tasks")
    require(client, rf"getpid\[20\] -> {client_pid:x}\b", "SpringBoard PID")
    replacement = require(daemon, r"posix_spawn\[244\].* path=/usr/sbin/notifyd .* setexec-category=\d+ .* -> 0\b",
                          "notifyd exec", proxy.end())
    if require(daemon, adopted, "notifyd bootstrap", replacement.end())[1] != proxy[1]:
        raise ValueError("notifyd lost its bootstrap task during exec")
    require(daemon, rf"getpid\[20\] -> {service_pid:x}\b", "notifyd PID", replacement.end())

    # Lookup is successful only if the original PID 1 receives the request,
    # authorizes the name and returns a live right on the matching reply port.
    lookup = require(client, rf"boot-lookup={re.escape(endpoint)} pid={client_pid}\s+"
                     r"ipc=send port=[0-9a-f]+ id=([0-9a-f]+) size=(\d+) kr=0 reply=([0-9a-f]+)\b",
                     "SpringBoard lookup")
    incoming = require(root, rf"guest-sender={client_pid}/\d+/\d+\s+ipc=deliver port=[0-9a-f]+ "
                       rf"id={lookup[1]} size={lookup[2]} sender={client_task} reply=([0-9a-f]+)\b",
                       "PID 1 receiving the lookup")
    granted = require(root, rf"ipc=send port={incoming[1]} id=([0-9a-f]+) size=(\d+) kr=0 reply=0\b",
                      "PID 1 answering the lookup", incoming.end())
    require(root, rf"path=mach-lookup path={re.escape(endpoint)} -> 0\b", "Mach lookup authorization",
            incoming.end(), granted.start())
    send_right = require(client, rf"ipc=send-right port=([0-9a-f]+)\s+ipc=deliver port={lookup[3]} "
                         rf"id={granted[1]} size={granted[2]} sender={launchd_task} reply=0\b",
                         "lookup send right", lookup.end())
    receive_right = require(daemon, r"ipc=receive-right port=([0-9a-f]+)\s+"
                            rf"ipc=deliver port=[0-9a-f]+ id=[0-9a-f]+ size=\d+ sender={launchd_task} reply=0\b",
                            "notifyd check-in", replacement.end())

    # Port names are task-local. Check each link independently, including
    # the translated send-once right and the MIG reply ID (request + 100).
    request = require(client, rf"ipc=send port={send_right[1]} id=([0-9a-f]+) size=(\d+) kr=0 reply=([1-9a-f][0-9a-f]*)\b",
                      "request on the returned send right", send_right.end())
    delivery = require(daemon, rf"ipc=deliver port={receive_right[1]} id={request[1]} size={request[2]} "
                       rf"sender={client_task} reply=([1-9a-f][0-9a-f]*)\b", "notifyd request", receive_right.end())
    reply_id = int(request[1], 16) + 100
    response = require(daemon, rf"ipc=send port={delivery[1]} id={reply_id:x} size=(\d+) kr=0 reply=0\b",
                       "notifyd reply", delivery.end())
    reply = require(client, rf"ipc=deliver port={request[3]} id={reply_id:x} size={response[1]} "
                    rf"sender={service_task} reply=0\b", "SpringBoard receiving the reply", request.end())
    shared = require(client, r"shm_open\[266\].* path=apple\.shm\.notification_center -> ([0-9a-f]+)(?=\r?\n)",
                     "notification shared memory", reply.end())
    require(client, rf"mmap\[197\] [0-9a-f]+ [0-9a-f]+ 1 [0-9a-f]+ {shared[1]} 0 -> [1-9a-f][0-9a-f]*\b",
            "read-only notification mapping", shared.end())
    return dict(launchd_task=launchd_task, client_task=client_task, service_task=service_task,
                client_pid=client_pid, service_pid=service_pid,
                service=endpoint, request_id=int(request[1], 16), reply_id=reply_id)


def check_service(root_log, trace_dir, identifiers):
    """Check PID 1 and its independently logged children from a single boot."""
    root = root_log.read_text(encoding="utf-8", errors="replace")
    check_startup(root, identifiers, trace_dir)
    spawn = re.compile(r"posix_spawn\[244\].* path=(\S+) .* ipc=boot-copy port=[0-9a-f]+ task=(\d+) "
                       r"pid=(\d+) host-pid=(\d+) suspended=0 -> 0\b")
    clients, daemons = [], []
    for child in spawn.finditer(root):
        if child[1] not in ("/System/Library/CoreServices/SpringBoard.app/SpringBoard", "/usr/libexec/xpcproxy"):
            continue
        path = trace_dir / f"{child[3]}.stderr.log"
        if not path.is_file():
            continue
        trace = path.read_text(encoding="utf-8", errors="replace")
        if child[1] != "/usr/libexec/xpcproxy":
            clients.append((child, trace))
        elif " path=/usr/sbin/notifyd spawn-attr=" in trace:
            daemons.append((child, trace))
    if not clients:
        raise ValueError("Missing successful SpringBoard spawn under PID 1")
    if not daemons:
        raise ValueError("Missing notifyd proxy under PID 1")
    # The original launch policy may have restarted a failed service. Keep
    # each pair of worker logs intact and require one complete exchange.
    failure = "Expected distinct Windows processes with a common launchd task"
    for child, client in clients:
        for proxy, daemon in daemons:
            if proxy[2] != child[2] or proxy[4] == child[4]:
                continue
            try:
                proof = check_exchange(root, client, daemon, int(child[3]), int(proxy[3]), int(child[2]))
            except ValueError as error:
                failure = str(error)
                continue
            return dict(proof, client_host_pid=int(child[4]), service_host_pid=int(proxy[4]))
    raise ValueError(failure)


def main():
    # Interleaved worker diagnostics can contain undecodable bytes. Keep
    # reporting the boot outcome even on a legacy Windows console code page.
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(errors="backslashreplace")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sysroot", type=Path)
    parser.add_argument("--host", type=Path, default=default_host())
    parser.add_argument("--system-data", type=Path)
    parser.add_argument("--service-trace", type=Path, metavar="DIRECTORY",
                        help="Replay root.log and per-PID worker logs from a completed boot")
    parser.add_argument("--timeout-ms", type=int, default=30000)
    parser.add_argument("--instruction-limit", type=int, default=2_000_000_000)
    parser.add_argument("--require-clean-exit", action="store_true",
                        help="Also fail if the runtime exits with nonzero status after the milestone")
    args = parser.parse_args()
    if args.service_trace and args.require_clean_exit:
        parser.error("A trace directory does not record the host exit code")
    if args.timeout_ms <= 0:
        parser.error("--timeout-ms must be positive")
    if args.instruction_limit <= 0:
        parser.error("--instruction-limit must be positive")
    try:
        identifiers = executable_uuids(args.sysroot / "sbin/launchd")
        if args.service_trace:
            proof = check_service(args.service_trace / "root.log", args.service_trace, identifiers)
            print(json.dumps(proof, indent=2))
            return 0
        data = ["--system-data", args.system_data] if args.system_data else []
        run = subprocess.run([args.host, "--boot", "--sysroot", args.sysroot, *data, "--trace",
                              "--timeout-ms", str(args.timeout_ms), "--instruction-limit", str(args.instruction_limit)], capture_output=True,
                             timeout=args.timeout_ms / 1000 + 10)
    except (OSError, ValueError, subprocess.TimeoutExpired) as error:
        parser.error(str(error))
    trace = run.stderr.decode("utf-8", errors="replace")
    print(f"Runtime exit code {run.returncode}")
    try:
        check_startup(trace, identifiers)
    except ValueError as error:
        print(trace[-1500:], file=sys.stderr)
        print(error, file=sys.stderr)
        return 1
    print("Early startup checkpoint reached.")
    for line in trace.splitlines():
        if "<Emergency>" in line:
            print(line[line.index("<Emergency>"):])
        elif line.startswith(("iuwp:", "system child:")):
            print(line)
    if run.returncode:
        print("Runtime stopped with an error. Full userspace boot is unverified.")
        if args.require_clean_exit:
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
