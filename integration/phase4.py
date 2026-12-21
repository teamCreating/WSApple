"""Run real ARM64 applications and expand one live WSApple system session."""

import argparse
import _winapi
from contextlib import contextmanager, redirect_stdout
import hashlib
import io
import json
from pathlib import Path
import plistlib
import queue
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from uuid import uuid4


EDITOR = "org.wsapple.editor"
ORIGINAL = "org.wsapple.original"
EXTRA = "org.wsapple.extra"
SLOW = "org.wsapple.slow"
FAULT = "org.wsapple.fault"
PREFERENCES = "com.apple.cfprefsd.xpc.daemon"


def require(ok, message):
    if not ok:
        raise AssertionError(message)


def catalog(program, ios, domain, value):
    def guest(*args, **options):
        return dict(program=program, args=args, **options)

    services = {
        EXTRA: guest("echo" if ios else "ready", EXTRA),
        SLOW: guest("stall", timeout_ms=3000),
        FAULT: guest("crash"),
    }
    apps = {
        EDITOR: guest("editor", ORIGINAL, requires=[ORIGINAL] if ios else []),
        "client": guest("client", EXTRA, requires=[EXTRA]),
        "reuse": guest("client", EXTRA, requires=[EXTRA]),
        "timeout": guest("client", SLOW, requires=[SLOW]),
        "failure": guest("client", FAULT, requires=[FAULT]),
    }
    if ios:
        services[ORIGINAL] = guest("echo", ORIGINAL)
        apps["ungranted"] = guest("client", EXTRA)
    else:
        ctl = "/bin/launchctl"
        defaults = "/usr/bin/defaults"
        query = ["print", "system/" + PREFERENCES]
        apps.update(
            before=dict(program=ctl, args=["print", "system"]),
            registered=dict(program=ctl, args=query, jobs=[PREFERENCES]),
            write=dict(program=defaults, args=["write", domain, "probe", "-string", value],
                       jobs=[PREFERENCES]),
            read=dict(program=defaults, args=["read", domain, "probe"]),
            after=dict(program=ctl, args=query),
            notify=dict(program="/usr/bin/notifyutil",
                        args=["-1", domain, "-s", domain, value, "-g", domain, "-p", domain]),
        )
    return dict(services=services, apps=apps)


@contextmanager
def session(command, directory, record):
    # Keep reading independently of the command timeout. A failure inside an
    # app must not leave the parent waiting indefinitely for its control reply.
    lines = queue.Queue()
    watched = {}
    errors = directory / "session.err"
    with errors.open("wb") as log, subprocess.Popen(
            command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log) as process:
        def reader():
            for line in process.stdout:
                lines.put(line)
            lines.put(None)

        def send(request):
            process.stdin.write(json.dumps(request).encode() + b"\n")
            process.stdin.flush()

        def call(event, op=None, **fields):
            if op:
                send(dict(op=op, **fields))
            try:
                line = lines.get(timeout=360 if op is None else 100)
            except queue.Empty:
                raise TimeoutError(f"Missing {event} reply for {op} {fields}") from None
            if line is None:
                raise RuntimeError(f"Session stopped before {event}, code {process.poll()}")
            reply = json.loads(line)
            record(reply)
            require(reply["event"] == event, f"Expected {event} for {fields}, got {reply}")
            if "name" in fields and event != "error":
                require(reply["name"] == fields["name"], f"Wrong application in {reply}")
            if event in ("boot", "opened"):
                # Retain handles so PID reuse cannot conceal a leaked process.
                pids = list(reply["services"].values())
                if event == "boot" or reply["name"] == EDITOR:
                    pids.append(reply["pid"])
                for pid in pids:
                    if pid and pid not in watched:
                        watched[pid] = _winapi.OpenProcess(_winapi.SYNCHRONIZE, False, pid)
            return reply

        drain = threading.Thread(target=reader, daemon=True)
        drain.start()
        try:
            yield call
            send(dict(op="shutdown"))
            require(process.wait(timeout=30) == 0, f"Session shutdown failed with {process.returncode}")
            for pid, handle in watched.items():
                require(_winapi.WaitForSingleObject(handle, 5000) == _winapi.WAIT_OBJECT_0,
                        f"Worker {pid} survived session shutdown")
            record(dict(event="shutdown", exited=list(watched)))
        except BaseException as error:
            if process.poll() is None:
                # EOF is the CLI's graceful fallback if a check fails before shutdown.
                process.stdin.close()
                try:
                    process.wait(timeout=15)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=10)
            error.add_note(errors.read_text(encoding="utf-8", errors="replace")[-2000:])
            raise
        finally:
            for handle in watched.values():
                _winapi.CloseHandle(handle)
            drain.join(timeout=3)


def editor_command(home, trace, number, command, text, depth, identity, record):
    path = home / f"edit-{number}"
    temp = path.with_suffix(".tmp")
    temp.write_text(command, encoding="utf-8")
    temp.rename(path)
    if command == "quit":
        return
    out = trace / f"{EDITOR}.out"
    end = time.monotonic() + 30
    while time.monotonic() < end:
        lines = out.read_bytes().split(b"\n") if out.exists() else []
        if len(lines) > number + 1:
            break
        time.sleep(.05)
    else:
        err = trace / f"{EDITOR}.err"
        raise TimeoutError(f"No response to edit {number}, stderr {err.read_bytes()[-1200:]!r}")
    require(lines[0].rstrip() == b"READY" and not path.exists(), "Editor did not consume command")
    result = lines[number].decode().rstrip("\r")
    record(dict(event="edit", command=command, result=result))
    match = re.fullmatch(r"pid=(\d+) connection=(\d+) round=(\d+) depth=(\d+) text=(.*)", result)
    require(match and match.groups()[2:] == (str(number), str(depth), text),
            f"Expected {text!r} at undo depth {depth} after {command!r}, got {result!r}")
    current = match[1], match[2]
    require(identity is None or current == identity, f"Editor or IPC handle changed {identity} → {current}")
    return current


def macos_checks(run, data, domain, value, record):
    before = run("before")
    rows = re.search(r"(?ms)^\s*services = \{\s*$(.*?)^\s*\}", before)
    require(rows and PREFERENCES not in rows[1] and "creator = launchd[1]" in before,
            "Expected PID 1 and no preferences daemon in the initial service table")
    core = {label: int(pid) for pid, label in re.findall(
        r"(?m)^\s*(\d+)\s+\S+\s+(\S+)\s*$", rows[1])}
    for label in ("com.apple.configd", "com.apple.opendirectoryd", "com.apple.notifyd"):
        require(core.get(label, 0) > 1, f"Missing running {label} in {core}")
    notice = run("notify").splitlines()
    require(f"{domain} {value}" in notice and domain in notice, f"Invalid notifyutil reply {notice}")
    record(dict(event="core", services=core, notifyutil=notice))

    idle = run("registered")
    require(f"system/{PREFERENCES} = {{" in idle and "state = not running" in idle and
            "runs = 0" in idle and "active = 0" in idle, f"Expected dormant job, got {idle}")
    run("write")
    observed = run("read").strip()
    prefs = data / "private/var/root/Library/Preferences" / f"{domain}.plist"
    persisted = plistlib.loads(prefs.read_bytes())["probe"]
    require(observed == persisted == value, f"Unexpected preference {observed!r} / {persisted!r}")
    active = run("after")
    pid = re.search(r"(?m)^\s*pid = (\d+)\s*$", active)
    require(pid and f"system/{PREFERENCES} = {{" in active and "state = running" in active and
            "immediate reason = ipc (mach)" in active and "active = 1" in active,
            f"Missing IPC-triggered job {active}")
    record(dict(event="demand", label=PREFERENCES, pid=int(pid[1]), domain=domain,
                read=observed, persisted=persisted))


def ios_exchange(trace, system, live):
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "iNT/tests"))
    from userspace import check_service, executable_uuids
    identifiers = executable_uuids(system / "sbin/launchd")
    deadline = time.monotonic() + 100
    while True:
        try:
            # While logs are still growing, the last message can be partial.
            with redirect_stdout(io.StringIO()):
                return check_service(trace / "root.log", trace, identifiers)
        except (OSError, ValueError):
            if not live or time.monotonic() >= deadline:
                raise
            time.sleep(1)


def ios_app_exchange(trace, proof, exchanges, record):
    names = [EDITOR, ORIGINAL, EXTRA, "client", "reuse", "ungranted"]
    logs = {name: (trace / f"{name}.err").read_text(encoding="utf-8", errors="replace")
            for name in names}
    tasks = {}
    for name, log in logs.items():
        attach = re.search(r"ipc=app-attach task=(\d+) pid=\d+", log)
        require(attach, f"{name} did not join the boot session")
        tasks[name] = int(attach[1])
    system = [proof[key] for key in ("launchd_task", "client_task", "service_task")]
    require(len(set(system + list(tasks.values()))) == len(system) + len(tasks),
            "Overlapping system and application tasks")
    for name, listener, count in [(EDITOR, ORIGINAL, exchanges), ("client", EXTRA, 1), ("reuse", EXTRA, 1)]:
        lookup = rf"ipc=lookup name={re.escape(listener)} port=[0-9a-f]+ kr=0 task={tasks[name]}\b"
        request = rf"ipc=recv port=[0-9a-f]+ id=4d size=40 kr=0 sender={tasks[name]}\b"
        reply = rf"ipc=recv port=[0-9a-f]+ id=4e size=40 kr=0 sender={tasks[listener]}\b"
        require(len(re.findall(lookup, logs[name])) == 1 and
                len(re.findall(request, logs[listener])) == len(re.findall(reply, logs[name])) == count,
                f"Expected a single lookup and {count} exchanges between {name} and {listener}")
    record(dict(event="application-ipc", tasks=tasks, editor_exchanges=exchanges))


def check(args, root):
    workspace = root / "workspace"
    subprocess.run([args.tool, "prepare", "--source", args.source, "--out", workspace],
                   stdout=subprocess.DEVNULL, check=True, timeout=240)
    inventory = json.loads((workspace / "workspace.json").read_text(encoding="utf-8"))
    firmware = inventory["firmware"]
    platform = firmware["platform"]
    ios = platform == "ios"
    data = Path(inventory["default_data"])
    if ios:
        home = data / hashlib.sha256(EDITOR.encode()).hexdigest() / "data"
        program = str(args.guest)
    else:
        home = data / "private/tmp"
        program = "/private/tmp/session-guest"
    evidence = root
    if args.evidence:
        args.evidence.mkdir(parents=True, exist_ok=True)
        evidence = Path(tempfile.mkdtemp(prefix=platform + "-", dir=args.evidence))
        print(f"Evidence in {evidence}", flush=True)
    trace = evidence / "trace"
    trace.mkdir()

    def record(event):
        line = json.dumps(event, ensure_ascii=False)
        print(line, flush=True)
        with (evidence / "events.jsonl").open("a", encoding="utf-8") as log:
            print(line, file=log)

    record({key: firmware[key] for key in ("platform", "build", "version")})
    domain = "org.wsapple.test." + uuid4().hex
    value = str(uuid4().int & 0x7fff_ffff)
    config = catalog(program, ios, domain, value)
    path = evidence / "catalog.json"
    path.write_text(json.dumps(config, indent=2), encoding="utf-8")
    command = [args.tool, "session", "--workspace", workspace, "--host", args.host,
               "--catalog", path, "--trace-dir", trace]
    if ios:
        command.extend(["--display", "390x844@2", "--process-limit", "42"])
    with session(command, evidence, record) as call:
        boot = call("boot")
        expected = dict.fromkeys(config["services"])
        require(Path(boot["data"]).samefile(data) and boot["services"] == expected,
                "Unexpected volume or eager service start")
        if not ios:
            # macOS clears /private/tmp during boot. Install the disposable
            # guest only once the session has admitted applications.
            shutil.copyfile(args.guest, home / Path(program).name)

        def open_app(name):
            return call("opened", "open", name=name)

        def wait(name):
            reply = call("exit", "wait", name=name, timeout_ms=45000)
            require(reply["code"] == 0, f"{name} exited with {reply['code']}")
            return (trace / f"{name}.out").read_text(encoding="utf-8")

        def run(name):
            opened = open_app(name)
            if name == "client":
                expected[EXTRA] = opened["services"][EXTRA]
                require(expected[EXTRA], "Missing second service")
            require(opened["services"] == expected, "Unexpected service start or restart")
            return wait(name)

        app = open_app(EDITOR)
        if ios:
            expected[ORIGINAL] = app["services"][ORIGINAL]
            require(expected[ORIGINAL], "Missing editor service")
        require(app["services"] == expected, "Editor started unrelated dependencies")
        identity, number = None, 0

        def edit(command, text="", depth=0):
            nonlocal identity, number
            number += 1
            identity = editor_command(home, trace, number, command, text, depth, identity, record)

        def unchanged():
            status = call("status", "status")
            require(status["pid"] == boot["pid"] and status["services"] == expected and
                    status["apps"] == {EDITOR: app["pid"]}, "Session or editor changed")
            edit("check", draft, 2)

        prefix, suffix = "Draft " + uuid4().hex[:8], " 中文"
        draft = prefix + suffix
        edit("append " + prefix, prefix, 1)
        edit("append " + suffix, draft, 2)
        require(open_app(EDITOR)["pid"] == app["pid"], "Reopening the editor replaced it")
        unchanged()
        if not ios:
            macos_checks(run, data, domain, value, record)
            unchanged()
        run("client")
        unchanged()
        run("reuse")
        unchanged()
        if ios:
            open_app("ungranted")
            denied = call("exit", "wait", name="ungranted", timeout_ms=45000)
            require(denied["code"] == 4, "Client without grants could look up a running service")
            unchanged()
        for name, service, reason in [("timeout", SLOW, "timed out"), ("failure", FAULT, "exited")]:
            error = call("error", "open", name=name)["error"]
            require(service in error and reason in error, f"Wrong startup error {error}")
            require(not (trace / f"{name}.out").exists(), "Dependent app started despite failed service")
            unchanged()
            edit("undo", prefix, 1)
            edit("append " + suffix, draft, 2)
        require(b"0xd4200020" in (trace / f"{FAULT}.err").read_bytes(), "Missing guest BRK fault")
        if ios:
            ios_exchange(trace, Path(firmware["system"]), live=True)
            unchanged()
        edit("undo", prefix, 1)
        edit("undo")
        edit("quit")
        wait(EDITOR)
        require(not call("status", "status")["apps"], "Editor still running after exit")
    if ios:
        proof = ios_exchange(trace, Path(firmware["system"]), live=False)
        record(dict(event="system-lookup", **proof))
        # One exchange before READY and one for each command except quit.
        ios_app_exchange(trace, proof, number, record)
    record(dict(event="passed", platform=platform))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("tool", "source", "host", "guest"):
        parser.add_argument("--" + name, type=lambda p: Path(p).resolve(strict=True), required=True)
    parser.add_argument("--evidence", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="wsapple-session-") as directory:
        check(args, Path(directory))


if __name__ == "__main__":
    main()
