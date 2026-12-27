"""Measure a trusted installed iOS app on the standalone Windows ARM64 host."""
import argparse
import json
import plistlib
import time
from pathlib import Path

from ios_windows import launcher, qpc, startup_times, trace_ticks
from lifecycle import desktop_window


def measure(options):
    bundle = options.bundle.resolve(strict=True)
    with (bundle / "Info.plist").open("rb") as stream:
        info = plistlib.load(stream)
    name = info["CFBundleExecutable"]
    if name != Path(name).name or not name:
        raise ValueError("invalid bundle executable")
    output = options.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    home = output / "home"
    home.mkdir()
    host = options.host.resolve(strict=True)
    runtime = output / "Runtime"
    runtime.mkdir()
    launcher.stage_uikit(bundle, runtime)
    command = [host, "--backend", "native", "--trace", "--network", "off",
               "--display", options.display, "--sysroot", options.sysroot.resolve(strict=True),
               "--home", home, "--bundle-id", info["CFBundleIdentifier"],
               "--uikit-runtime", runtime, "--window"]
    for item in options.guest_env:
        command.extend(["--guest-env", item])
    command.append(bundle / name)
    with desktop_window(command, output) as app:
        log = bytearray()

        def painted():
            log.extend(app.trace.read())
            return b"iUWP first-paint-qpc=" in log and log.endswith(b"\n")

        app.wait(painted, "first visible paint", timeout=options.timeout)
        if b"backend=native" not in log.splitlines():
            raise AssertionError("missing native execution marker")
        host_ms, _ = startup_times(bytes(log))
        report = dict(bundle=info["CFBundleIdentifier"], version=info["CFBundleShortVersionString"],
                      build=info["CFBundleVersion"], display=options.display, host_ms=host_ms)
        print(report, flush=True)
        (output / "startup.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        entry, frequency = trace_ticks(bytes(log), b"iUWP startup-qpc=", 2)
        deadline = time.monotonic() + options.observe
        image = app.client_image()
        image.save(output / "first.png")
        while True:
            if "content_ms" not in report and any(hi > lo for lo, hi in image.getextrema()):
                report["content_ms"] = (qpc() - entry) * 1000 / frequency
                image.save(output / "content.png")
                print(report, flush=True)
                (output / "startup.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
            if time.monotonic() >= deadline:
                break
            time.sleep(1)
            image = app.client_image()
        if options.observe:
            image.save(output / "later.png")
        app.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("bundle", "host", "sysroot", "output"):
        parser.add_argument("--" + arg, type=Path, required=True)
    parser.add_argument("--display", required=True)
    parser.add_argument("--guest-env", action="append", default=[])
    parser.add_argument("--timeout", type=int, default=300)
    parser.add_argument("--observe", type=int, default=0, help="seconds to sample for nonuniform window content")
    measure(parser.parse_args())
