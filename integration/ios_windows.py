"""Launch real iOS shortcuts with the Windows shell on a private desktop."""

import _winapi
import argparse
from contextlib import contextmanager
import ctypes as ct
from ctypes import wintypes as wt
import hashlib
import json
from pathlib import Path
import plistlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zipfile

from PIL import ImageChops
from PIL.PngImagePlugin import PngInfo

from ios_editor import exercise_editor
from ios_evidence import experiment_metadata

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "iNT/tests"))
from cache import macho_commands
from calculator import digits, frame
from ipa import launcher
from lifecycle import Process, Window, enum_proc, isolated_desktop, spawn, user
from parallel_apps import verified_releases, visible

SHELL = [shutil.which("pwsh"), "-NoProfile", "-NonInteractive", "-File",
         ROOT / "integration/ios_link.ps1", "-Link"]
user.GetPropW.argtypes = [wt.HWND, wt.LPCWSTR]
user.GetPropW.restype = wt.HANDLE
user.IsWindowVisible.argtypes = [wt.HWND]
kernel = ct.WinDLL("kernel32", use_last_error=True)
kernel.CreateJobObjectW.argtypes = [wt.LPVOID, wt.LPCWSTR]
kernel.CreateJobObjectW.restype = wt.HANDLE
kernel.AssignProcessToJobObject.argtypes = [wt.HANDLE, wt.HANDLE]
kernel.TerminateJobObject.argtypes = [wt.HANDLE, wt.UINT]


def windows(desktop):
    found = {}

    @enum_proc
    def visit(hwnd, unused):
        if user.IsWindowVisible(hwnd):
            name, pid = ct.create_unicode_buffer(128), wt.DWORD()
            user.GetClassNameW(hwnd, name, len(name))
            # Windows creates its own input method surfaces in the host.
            # Count iNT windows and detect exposed consoles or error dialogs.
            if name.value in ("iUWP.Desktop", "ConsoleWindowClass", "#32770"):
                user.GetWindowThreadProcessId(hwnd, ct.byref(pid))
                found[hwnd] = (pid.value, name.value)
        return True

    user.EnumDesktopWindows(desktop[1], visit, 0)
    return found


class Shortcut:
    def __init__(self, options, workspace, desktop, name, identifier, *flags):
        self.desktop = desktop
        self.require_native = getattr(options, "require_native", False)
        self.name = name
        self.link = workspace / (name + ".lnk")
        self.logs = workspace / name
        self.logs.mkdir()
        self.identifier = identifier
        host = ("-HostPath", options.host) if options.host is not None else ()
        details = json.loads(subprocess.check_output([
            *SHELL, self.link, "-Workspace", workspace, "-App", identifier, "-Tool", options.tool,
            "-Python", sys.executable, *host, "-Display", "390x844",
            "-TraceDirectory", self.logs, *flags]))
        self.home = Path(details["home"]) if details["home"] else None
        self.identity = details["id"]
        if bool(self.home) != bool(self.identity):
            raise AssertionError("taskbar identity must follow the persistent home")

    @contextmanager
    def start(self):
        before = set(self.logs.glob("window-*.log"))
        output = self.logs / f"shell-{len(before)}.out"
        errors = output.with_suffix(".err")
        timing = self.logs / f"shell-{len(before)}.qpc"
        # The shell proxy waits for a GUI executable, which may itself be
        # waiting on an error dialog before a native app window exists.
        job = kernel.CreateJobObjectW(None, None)
        if not job:
            raise ct.WinError(ct.get_last_error())
        child = None
        try:
            child = spawn([*SHELL, self.link, "-Launch", "-TimingPath", timing],
                          self.desktop[0], output, errors)
            if not kernel.AssignProcessToJobObject(job, child.handle):
                raise ct.WinError(ct.get_last_error())
            end = time.monotonic() + 60
            while not (logs := set(self.logs.glob("window-*.log")) - before):
                if any(kind == "#32770" for _, kind in windows(self.desktop).values()):
                    raise AssertionError(f"launch dialog for {self.name}")
                if not _winapi.WaitForSingleObject(child.handle, 50) or time.monotonic() > end:
                    raise AssertionError(f"no host log for {self.name}: {windows(self.desktop)}")
            log, = logs
            yield log, output, timing
            if _winapi.WaitForSingleObject(child.handle, 15000):
                raise TimeoutError(f"shortcut did not exit: {self.name}")
            if _winapi.GetExitCodeProcess(child.handle):
                raise AssertionError(f"shortcut failed: {self.name}")
        except Exception as exc:
            if errors.exists():
                exc.add_note(errors.read_text(errors="replace")[-1000:])
            for log in set(self.logs.glob("window-*.log")) - before:
                with log.open("rb") as trace:
                    trace.seek(max(0, log.stat().st_size - 1500))
                    exc.add_note(trace.read().decode(errors="replace"))
            raise
        finally:
            if child:
                if _winapi.WaitForSingleObject(child.handle, 0):
                    kernel.TerminateJobObject(job, 1)
                    if _winapi.WaitForSingleObject(child.handle, 5000):
                        _winapi.TerminateProcess(child.handle, 1)
                _winapi.CloseHandle(child.handle)
            _winapi.CloseHandle(job)

    @contextmanager
    def open(self):
        previous = windows(self.desktop)
        with self.start() as (log, output, timing), log.open("rb") as trace:
            end = time.monotonic() + 40
            while not (added := windows(self.desktop).keys() - previous.keys()):
                if time.monotonic() > end:
                    raise TimeoutError(f"waiting for {self.name}")
                time.sleep(.05)
            hwnd, = added
            pid, kind = windows(self.desktop)[hwnd]
            if kind != "iUWP.Desktop":
                raise AssertionError(f"unexpected visible window {kind}")
            # Keep a handle to the native host, independent of the link target.
            handle = _winapi.OpenProcess(0x101001, False, pid)  # synchronize, query, terminate
            try:
                app = Window(Process(handle=handle, pid=pid), self.desktop[1],
                             output, trace, self.desktop[0])
                app.marker(b"frame submitted")
                app.wait(lambda: visible(app), "visible app", timeout=40)
                if self.require_native:
                    with log.open("rb") as startup:
                        backend = next((line.strip() for line in startup if line.startswith(b"backend=")), None)
                    if backend != b"backend=native":
                        raise AssertionError(f"{self.name} expected native execution, got {backend!r}")
                    app.wait(lambda: b"iUWP first-paint-qpc=" in log.read_bytes(),
                             "native first paint", timeout=15)
                    start = int(timing.read_text(encoding="ascii"))
                    host_ms, shell_ms = startup_times(log.read_bytes(), start)
                    print(f"{self.name} PID {pid} first paint host_ms={host_ms:.2f} "
                          f"shortcut_ms={shell_ms:.2f}", flush=True)
                with log.open("rb") as header:
                    identity = next(line.split(b"desktop app-id=")[1].strip().decode()
                                    for line in header if b"desktop app-id=" in line)
                if ((self.identity and self.identity != identity) or not user.GetPropW(hwnd, identity)
                        or app.hwnd != hwnd or windows(self.desktop).keys() - previous.keys() != {hwnd}):
                    raise AssertionError(f"shortcut={self.identity}, taskbar={identity}, "
                                         f"property={user.GetPropW(hwnd, identity)}, HWND={app.hwnd}/{hwnd}, "
                                         f"windows={windows(self.desktop)}, previous={previous}")
                print(f"{self.name} PID {pid} HWND {hwnd} {identity}", flush=True)
                yield app
                app.close()
            finally:
                if _winapi.WaitForSingleObject(handle, 0):
                    user.PostMessageW(hwnd, 0x10, 0, 0)
                    if _winapi.WaitForSingleObject(handle, 15000):
                        _winapi.TerminateProcess(handle, 1)
                        _winapi.WaitForSingleObject(handle, 10000)
                _winapi.CloseHandle(handle)

    def restore(self, app, ready=None, measure=False):
        if measure:
            # Keep lifecycle marker reads independent of performance evidence.
            with open(app.trace.name, "rb") as window_trace:
                window_trace.seek(0, 2)
                return self._restore(app, ready, window_trace)
        return self._restore(app, ready)

    def _restore(self, app, ready, window_trace=None):
        measure = window_trace is not None
        before = windows(self.desktop)
        app.minimize(True)
        with self.start() as (log, _, timing):
            if measure:
                log_seen = qpc()
            restored = None

            def drawable():
                nonlocal restored
                if user.IsIconic(app.hwnd):
                    return False
                if measure and restored is None:
                    restored = qpc()
                return min(app.client_extent()) > 0

            app.wait(drawable, "shortcut restore with a nonempty client", timeout=15,
                     poll_ms=2 if measure else 50)
            if measure:
                client_ready = qpc()
            if ready is not None:
                app.wait(ready, "restored application content", timeout=15,
                         poll_ms=5 if measure else 50)
            elapsed = None
            if measure:
                content = qpc()
                start = int(timing.read_text(encoding="ascii"))
                frequency = ct.c_longlong()
                if not kernel.QueryPerformanceFrequency(ct.byref(frequency)):
                    raise ct.WinError(ct.get_last_error())
                elapsed = [(tick - start) * 1000 / frequency.value
                           for tick in (log_seen, restored, client_ready, content)]
        trace = log.read_bytes()
        if (before != windows(self.desktop) or not app.owns(app.hwnd)
                or b"iUWP window reused" not in trace):
            raise AssertionError("relaunch did not keep the original PID and HWND")
        if measure:
            elapsed.extend(activation_trace_times(trace, start, frequency.value))
            request, _ = trace_ticks(trace, b"iUWP restore-qpc=", 2)
            elapsed.append(window_size_restore_time(window_trace, request, start, frequency.value))
        print(f"{self.name} restored PID {app.process.pid} HWND {app.hwnd}", flush=True)
        return elapsed


def calculate(primary, other, record):
    with primary.open() as app:
        for key, x, y in (("2", .377, .825), ("3", .618, .825), ("=", .862, .936)):
            before = digits(frame(app))
            if key == "3":
                app.click(.862, .825)  # +
            app.click(x, y)
            app.wait(lambda: ImageChops.difference(before, digits(frame(app))).getbbox(), key, timeout=30)
        result = frame(app)
        record("calculator-result", result)
        with other.open() as second:
            if (app.process.pid == second.process.pid or primary.identity == other.identity
                    or digits(frame(second)) == digits(result)):
                raise AssertionError("the isolated app inherited the primary state")
            second.minimize(True)
            primary.restore(app)
            if not user.IsIconic(second.hwnd) or digits(frame(app)) != digits(result):
                raise AssertionError("wrong environment restored or result changed")
            record("calculator-restored", frame(app))
            app.minimize(True)
            other.restore(second)
            if not user.IsIconic(app.hwnd):
                raise AssertionError("isolated shortcut woke the primary window")
    prefs = Path("Library/Preferences") / f"{primary.identifier}.plist"
    for shortcut, expected in ((primary, [("2 + 3", "5", 5)]), (other, [])):
        path = shortcut.home / prefs
        values = plistlib.loads(path.read_bytes()) if path.exists() else {}
        history = json.loads(values.get("calculationHistory.v1", "[]"))
        actual = [(row["expression"], row["result"], row["value"]) for row in history]
        if actual != expected:
            raise AssertionError(f"{shortcut.name} history {actual}")
        print(f"{shortcut.name} history {actual}", flush=True)


def temporary_windows(workspace, shortcut):
    base = workspace / "environments/temporary"
    if shortcut.home or base.exists():
        raise AssertionError("shortcut creation allocated a temporary environment")
    with shortcut.open() as first:
        original, = base.iterdir()
        with shortcut.open() as second:
            if first.hwnd == second.hwnd or len(list(base.iterdir())) != 2:
                raise AssertionError("temporary window or volume was reused")
        if list(base.iterdir()) != [original] or not first.owns(first.hwnd):
            raise AssertionError("the second exit affected the first session")
    if any(base.iterdir()):
        raise AssertionError("temporary data left after host exit")
    print("Two concurrent temporary windows closed and released their own data.", flush=True)


def check_framework(trace, framework, signed_size):
    # dyld first inspects the file with a read-only mapping. Require the RX
    # text segment on the verified descriptor before it is closed or reused.
    verified = re.compile(rb"fcntl\[\d+\] (\w+) .* verified-library=/App/" + re.escape(framework.encode())
                          + rb" bytes=([1-9]\d*) -> 0\b")
    mapping = re.compile(rb"mmap\[\d+\] \w+ \w+ 5 \w+ (\w+) 0 -> [1-9a-f][0-9a-f]*\b")
    closed = re.compile(rb"close\[\d+\] (\w+) ")
    fd = None
    for line in trace:
        if match := verified.search(line):
            if int(match[2]) != signed_size:
                raise AssertionError(f"verified code range differs from LC_CODE_SIGNATURE for {framework}")
            fd = match[1]
        elif fd and (match := closed.search(line)) and match[1] == fd:
            fd = None
        elif fd and (match := mapping.search(line)) and match[1] == fd:
            print(f"Verified and mapped {framework}", flush=True)
            return
    raise AssertionError(f"no verified executable mapping for {framework}")


def exercise_routing(workspace, shortcut, ipa, record, activation_repeat=0):
    location = launcher.location(workspace / "Apps", shortcut.identifier)
    manifest, bundle = launcher.installation(location, shortcut.identifier)
    # This release embeds one framework. Read its executable and signature
    # boundary from the installed metadata independently of the host trace.
    folder, = (bundle / "Frameworks").glob("*.framework")
    info = plistlib.loads((folder / "Info.plist").read_bytes())
    executable = folder / info["CFBundleExecutable"]
    framework = executable.relative_to(bundle).as_posix()
    binary = executable.read_bytes()
    signature, = (at for command, at in macho_commands(binary) if command == 0x1d)
    signed_size, = struct.unpack_from("<I", binary, signature + 8)

    def selected(image, tab):
        # All icons can be blue. Only the selected tab has a blue caption.
        active = []
        for i in range(3):
            caption = image.crop((i * 130, 829, (i + 1) * 130, 844))
            colors = caption.getcolors(caption.width * caption.height)
            if sum(n for n, (r, g, b) in colors if b - r > 80 and b - g > 40) > 15:
                active.append(i)
        return active == [tab]

    with shortcut.open() as app:
        with open(app.trace.name, "rb") as trace:
            check_framework(trace, framework, signed_size)
        app.wait(lambda: selected(frame(app), 0), "routing Query tab", timeout=30)
        query = frame(app)
        record("routing-launch", query)
        app.click(.5, .965)
        app.marker(b"pointer up")
        app.marker(b"idle frame submitted after input")

        def favorites(attempts=None):
            start = time.perf_counter_ns()
            image = frame(app)
            captured = time.perf_counter_ns()
            body = image.crop((0, 0, 390, 790))
            changed = ImageChops.difference(image, query).crop((0, 0, 390, 790)).convert("L")
            low, high = body.convert("L").getextrema()
            valid = selected(image, 1) and high - low > 80 and sum(changed.histogram()[32:]) > 1000
            if attempts is not None:
                checked = time.perf_counter_ns()
                attempts.append({"frame_ms": (captured - start) / 1e6,
                                 "validation_ms": (checked - captured) / 1e6, "valid": valid})
            return valid

        app.wait(favorites, "routing Favorites content", timeout=30)
        record("routing-favorites", frame(app))
        shortcut.restore(app, ready=favorites)
        record("routing-restored", frame(app))
        samples = []
        for _ in range(activation_repeat):
            attempts = []
            elapsed = shortcut.restore(app, ready=lambda: favorites(attempts), measure=True)
            samples.append((*elapsed, attempts))
    # This pinned release ships thin arm64 images. Launch must leave both intact.
    with zipfile.ZipFile(ipa) as archive:
        prefix, = (name.removesuffix("Info.plist") for name in archive.namelist()
                   if name.count("/") == 2 and name.endswith(".app/Info.plist"))
        for relative in ("Info.plist", manifest["executable"], framework):
            if (bundle / relative).read_bytes() != archive.read(prefix + relative):
                raise AssertionError(f"installed file differs from the original IPA: {relative}")
    return samples


def query_train(shortcut, train, record):
    # The online case starts with an empty container. The offline test above
    # must never supply saved results or an existing process for this launch.
    with shortcut.open() as app:
        app.click(.33, .072)
        app.marker(b"pointer up")
        for char in train:
            app.post(0x102, ord(char), 1)  # WM_CHAR
        app.click(.5, .124)
        app.marker(b"pointer up")

        image = None

        def results():
            # Look for multiple populated train/date rows. A title, spinner
            # or error dialog alone cannot satisfy these checks.
            nonlocal image
            image = frame(app)
            for y in (44, 88, 132):
                for left, right in ((44, 215), (230, 382)):
                    field = image.crop((left, y, right, y + 44)).convert("L")
                    if sum(field.histogram()[:175]) < 80:
                        return False
            return True

        try:
            app.wait(results, f"live routing results for {train}", timeout=75, poll_ms=250)
        except TimeoutError as error:
            record("routing-online-timeout", image)
            with open(app.trace.name, "rb") as trace:
                trust_replies = sum(b"trustd reply " in line for line in trace)
            error.add_note(f"Guest TLS trust replies during this launch: {trust_replies}")
            raise
        record("routing-online", image)
        with open(app.trace.name, "rb") as trace:
            if not any(re.search(rb"trustd reply .* verdict=4\b", line) for line in trace):
                raise AssertionError("no successful system TLS trust evaluation")
        print(f"Online routing query {train} displayed train and date rows.", flush=True)


@contextmanager
def disposable_workspace():
    # Shell links need ordinary paths, but saved application state under two
    # hashed directory names can exceed MAX_PATH during recursive cleanup.
    root = tempfile.mkdtemp(prefix="WSApple iOS ")
    try:
        yield root
    finally:
        path = str(Path(root).absolute())
        if not path.startswith("\\\\?\\"):
            path = "\\\\?\\UNC\\" + path[2:] if path.startswith("\\\\") else "\\\\?\\" + path
        shutil.rmtree(path)


def exercise(options):
    def record(name, image):
        if experiment:
            metadata = PngInfo()
            metadata.add_text("WSApple experiment host", json.dumps(experiment["host"], ensure_ascii=False))
            metadata.add_text("WSApple guest model", experiment["guest_model_label"])
            guest = experiment["guest_os"]
            metadata.add_text("WSApple guest iOS", f"{guest['version']} ({guest['build']})")
            image.save(options.evidence / (name + ".png"), pnginfo=metadata)

    if options.evidence:
        options.evidence.mkdir(parents=True, exist_ok=True)
    with disposable_workspace() as temp, isolated_desktop() as desktop:
        workspace = Path(temp) / "工作 区"
        info = json.loads(subprocess.check_output([options.tool, "prepare", "--source",
                                                   options.sysroot, "--out", workspace]))
        experiment = experiment_metadata(info["firmware"], options.guest_model) if options.evidence else None
        if experiment:
            (options.evidence / "experiment.json").write_text(
                json.dumps(experiment, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        print("iOS", info["firmware"]["version"], info["firmware"]["build"], flush=True)
        labels = [key for key in ("calculator", "filemanager", "routing") if getattr(options, key)]
        for label, identifier, digest in verified_releases(*labels):
            ipa = getattr(options, label)
            with ipa.open("rb") as source:
                if hashlib.file_digest(source, "sha256").hexdigest() != digest:
                    raise ValueError(f"Unexpected release asset for {identifier}")
            if launcher.install(workspace / "Apps", ipa, expected_id=identifier):
                raise RuntimeError(f"Installation failed for {identifier}")
            primary = Shortcut(options, workspace, desktop, label, identifier)
            if label == "calculator":
                isolated = Shortcut(options, workspace, desktop, "isolated", identifier,
                                    "-Isolated", '工作 "A"\\')
                calculate(primary, isolated, record)
                temporary_windows(workspace, Shortcut(options, workspace, desktop,
                                                      "temporary", identifier, "-Temporary"))
            elif label == "routing":
                samples = exercise_routing(workspace, primary, ipa, record, options.activation_repeat)
                if samples:
                    write_activation_report(options, experiment, identifier, samples, ipa)
                if options.routing_train:
                    online = Shortcut(options, workspace, desktop, "routing-online", identifier,
                                      "-Temporary", "-Network", "client")
                    query_train(online, options.routing_train, record)
            else:
                document = primary.home / "Documents/Vault/Example.txt"
                document.parent.mkdir()
                document.write_bytes(b"Start")
                with primary.open() as app:
                    exercise_editor(app, document, record, lambda: primary.restore(app))
                if document.read_bytes() != "Start中文测试".encode():
                    raise AssertionError("saved text changed after closing")
                print("Cancel preserved Start. Saved Start中文测试 as UTF-8.", flush=True)


def qpc():
    counter = ct.c_longlong()
    if not kernel.QueryPerformanceCounter(ct.byref(counter)):
        raise ct.WinError(ct.get_last_error())
    return counter.value


def trace_ticks(trace, prefix, count):
    records = [line.removeprefix(prefix) for line in trace.splitlines() if line.startswith(prefix)]
    if not records:
        return (None,) * count
    if len(records) != 1 or not re.fullmatch(rb"[0-9]+(?:,[0-9]+){%d}" % (count - 1), records[0]):
        raise ValueError(f"invalid {prefix.decode()} timing record")
    return tuple(map(int, records[0].split(b",")))


def startup_times(trace, shell_start=None):
    entry, frequency = trace_ticks(trace, b"iUWP startup-qpc=", 2)
    paint, = trace_ticks(trace, b"iUWP first-paint-qpc=", 1)
    if not frequency or paint is None or paint < entry or (shell_start is not None and shell_start > entry):
        raise ValueError("missing or inconsistent startup timestamps")
    host_ms = (paint - entry) * 1000 / frequency
    shell_ms = (paint - shell_start) * 1000 / frequency if shell_start is not None else None
    return host_ms, shell_ms


def activation_trace_times(trace, start, frequency):
    launcher = trace_ticks(trace, b"WSApple activation-qpc=", 5)
    native = trace_ticks(trace, b"iUWP activation-qpc=", 1)
    restore = trace_ticks(trace, b"iUWP restore-qpc=", 2)
    # The child can enter its activation handler before spawn() returns.
    # ShowWindowAsync can return after another thread observes the window.
    for stream in ((*launcher[:4], *native, *restore), launcher):
        present = [start, *(tick for tick in stream if tick is not None)]
        if present != sorted(present):
            raise ValueError("inconsistent activation timestamps")
    return [None if tick is None else (tick - start) * 1000 / frequency
            for tick in (*restore, *launcher, *native)]


def window_size_restore_time(trace, request, start, frequency):
    """Return the original window's first restore WM_SIZE after the helper's request."""
    if request is None:
        return None
    prefix = b"iUWP window-size-restored-qpc="
    for line in trace:
        if line.startswith(prefix) and line.endswith(b"\n"):
            tick, = trace_ticks(line, prefix, 1)
            if tick >= request:
                return (tick - start) * 1000 / frequency
    return None


def activation_metrics(content):
    """Evaluate the full shortcut-to-content latency using nearest ranks."""
    ordered = sorted(content)
    if not ordered:
        raise ValueError("activation measurements require at least one restore")
    metrics = {"percentile_method": "nearest-rank", "targets": {}}
    for percentile, limit in ((50, 300), (95, 500)):
        field = f"p{percentile}_ms"
        rank = (len(ordered) * percentile + 99) // 100
        value = ordered[rank - 1]
        metrics[field] = value
        metrics["targets"][field] = {"limit_ms": limit, "met": value <= limit}
    return metrics


def write_activation_report(options, experiment, identifier, samples, ipa):
    (log_seen, restored, client_ready, content, request, returned, launcher_entry, lookup, resolved,
     spawn, spawned, native_entry, window_size_restored, attempts) = zip(*samples)
    def digest(path):
        with path.open("rb") as stream:
            return hashlib.file_digest(stream, "sha256").hexdigest()

    report = {
        **experiment,
        "application": identifier,
        "repeat": len(samples),
        "latency_definition": "elapsed from shell invocation request to each observation, ending with restored Favorites content",
        "clock": "Windows QueryPerformanceCounter",
        **activation_metrics(content),
        "log_observed_ms": log_seen,
        "launcher_entry_ms": launcher_entry,
        "workspace_lookup_start_ms": lookup,
        "workspace_lookup_end_ms": resolved,
        "native_spawn_start_ms": spawn,
        "native_spawn_return_ms": spawned,
        "native_activation_entry_ms": native_entry,
        "restore_request_ms": request,
        "restore_return_ms": returned,
        "window_size_restored_entry_ms": window_size_restored,
        "non_iconic_observed_ms": restored,
        "client_ready_ms": client_ready,
        "activation_restore_ms": content,
        "content_attempts": attempts,
        "sha256": {
            "tool": digest(options.tool),
            "shortcut_target": digest(options.tool.with_name("wsapple-window.exe")),
            "host": digest(options.host),
            "ipa": digest(ipa),
            "harness": digest(Path(__file__)),
            "shortcut_helper": digest(ROOT / "integration/ios_link.ps1"),
            "window_helper": digest(ROOT / "iNT/tests/lifecycle.py"),
        },
    }
    path = options.evidence / "activation-performance.json"
    path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"Activation performance report {path}", flush=True)
    for field, target in report["targets"].items():
        status = "met" if target["met"] else "exceeded"
        print(f"{field}={report[field]} (limit {target['limit_ms']} ms, {status})", flush=True)


def parse_options(args=None):
    parser = argparse.ArgumentParser(description=__doc__)
    for argument in ("tool", "host", "sysroot"):
        parser.add_argument("--" + argument, type=Path, required=True)
    for argument in ("calculator", "filemanager", "routing", "evidence"):
        parser.add_argument("--" + argument, type=Path)
    parser.add_argument("--require-native", action="store_true", help="verify the native host trace for each window")
    parser.add_argument("--routing-train", help="also query this train number online in a fresh container")
    parser.add_argument("--activation-repeat", type=int, default=0,
                        help="measure this many routing window restores")
    parser.add_argument("--guest-model", type=str.strip, help="actual guest model label for saved evidence")
    options = parser.parse_args(args)
    if options.routing_train is not None:
        if not options.routing or not re.fullmatch(r"[A-Za-z]*[0-9]+", options.routing_train):
            parser.error("--routing-train requires --routing and a train number such as G2")
    if not 0 <= options.activation_repeat <= 64:
        parser.error("--activation-repeat must be between 0 and 64")
    if options.activation_repeat and (not options.routing or not options.evidence):
        parser.error("--activation-repeat requires --routing and --evidence")
    if options.evidence and not options.guest_model:
        parser.error("--evidence requires an explicit --guest-model label")
    if bool(options.calculator) != bool(options.filemanager) or not (options.calculator or options.routing):
        parser.error("supply --calculator and --filemanager together, --routing, or both")
    return options


if __name__ == "__main__":
    exercise(parse_options())
