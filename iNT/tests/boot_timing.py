"""Summarize launchd probe gaps and cumulative background queue counters."""
import argparse
import json
import re
from pathlib import Path

from phase5a import APP_PATHS, IMAGE, SERVICES, TARGETS

TICK = re.compile(rb"pc=[0-9a-f]+ trap\[-3\] -> ([0-9a-f]+)")
DIVISOR = re.compile(rb"boot-clock divisor=(\d+)\b")
SPAWN = re.compile(rb"pc=[0-9a-f]+ posix_spawn\[244\] ")
FULL = re.compile(rb"\bchild-table-full=(\d+)/(\d+)\b")
RX = re.compile(rb"ipc=recv port=\w+ id=\w+ size=\d+ kr=0 sender=\d+\s+"
                rb"audit-pid=(\d+) audit-uid=\d+ audit-gid=\d+ audit-version=(\d+)")
POLL = re.compile(rb"iUWPBootPoll samples=(\d+) overdue_idle=(\d+) poll_us=(\d+) wakes=(\d+)"
                  rb"(?: stable=(\d+) unwatched=(\d+) backed_off=(\d+)(?: registered=(\d+)(?: extended=(\d+))?)?)?")


SERVER_POLL = re.compile(rb"iUWPBootPoll pid=(\d{1,10}) calls=1024 names=(\d{1,10}) pending=(\d{1,10}) "
                         rb"wait_us=(\d{1,20}) held_us=(\d{1,20}) sender_us=(\d{1,20})")
INIT_POLL = re.compile(rb"iUWPInitPoll scans=(\d{1,20}) overdue=(\d{1,20}) poll_us=(\d{1,20}) "
                       rb"wakes=(\d{1,20}) watched=(\d{1,20}) batches=(\d{1,20})"
                       rb"(?: first=(\d{1,20}) first_us=(\d{1,20}) first_failed=(\d{1,20})"
                       rb" extra=(\d{1,20}) extra_us=(\d{1,20}) extra_failed=(\d{1,20})"
                       rb" senders=(\d{1,20}) once=(\d{1,20}))?")
BOARD_POLL = re.compile(INIT_POLL.pattern.replace(b"iUWPInitPoll", b"iUWPSpringBoardPoll"))
FOREGROUND_POLL = re.compile(INIT_POLL.pattern.replace(b"iUWPInitPoll", b"iUWPForegroundPoll"))
INIT_TRAP = re.compile(rb"iUWPInitTrap end_ms=(\d{1,20}) trap=(-?\d{1,10}) calls=(\d{1,20}) "
                       rb"total_us=(\d{1,20}) peak_us=(\d{1,20})")
LSD_TRAP = re.compile(INIT_TRAP.pattern.replace(b"iUWPInitTrap", b"iUWPLsdTrap"))
RENAME_FIELDS = ("source_us", "target_us", "commit_us", "cleanup_us", "flush_us")
PROVIDER_RENAME = re.compile(b"iUWPProviderRename " + b" ".join(
    name.encode() + rb"=(\d{1,20})" for name in RENAME_FIELDS))
PROVIDER_TRAP = re.compile(INIT_TRAP.pattern.replace(b"iUWPInitTrap", b"iUWPProviderTrap"))
PROVIDERS = {SERVICES[label] for label in (
    "com.apple.cfprefsd.xpc.daemon", "com.apple.mobile.installd", "com.apple.iconservices.iconservicesagent",
    "com.apple.containermanagerd", "com.apple.containermanagerd.system")}
# A manifest can still be observed when the container fails to publish.
# Count only complete local rename results. No trace means no observation.
CONTAINER_ID = rb"[0-9A-Fa-f]{8}(?:-[0-9A-Fa-f]{4}){3}-[0-9A-Fa-f]{12}"
CONTAINER_MOVE = re.compile(
    rb"pc=[0-9a-f]+ rename\[128\] [0-9a-f]+ [0-9a-f]+ "
    rb"path=/private/var/mobile/Containers/Staging/" + CONTAINER_ID +
    rb" path=/private/var/mobile/Containers/((?:Data|Shared)/[A-Za-z0-9_]{1,64})/" + CONTAINER_ID +
    rb" -> (?:0|errno ([1-9a-f][0-9a-f]{0,7}))\r?\n")
LSD_BUDGET = re.compile(rb"iUWPLsdBudget end_ms=(\d{1,20}) charged=(\d{1,20})")
CPU_FIELDS = ("host", "elapsed_ms", "process_cpu_ms", "emu_ms", "translation_ms", "interrupt_ms",
              "scheduler_ms", "wait_ms", "blocks", "pages", "tlb_fills")
HOST_FIELDS = ("faults", "resident_kib", "read_bytes", "write_bytes", "other_ops")
CPU = re.compile(b"iUWPBootCpu " + b" ".join(key.encode() + rb"=(\d{1,20})" for key in CPU_FIELDS)
                 + b"(?: " + b" ".join(key.encode() + rb"=(\d{1,20})" for key in HOST_FIELDS) + b")?")


LOAD_FIELDS = ("pid", "version", "initial", "creation_age_us", "prepare_us", "image_us",
               "engine_us", "setup_us", "load_us")
LOAD = re.compile(b"iUWPWorkerLoad " + b" ".join(key.encode() + rb"=(\d{1,20})" for key in LOAD_FIELDS))


GPU_PROBE = re.compile(rb"boot-gpu-probe clear=([01]) elapsed_ms=(\d{1,20})")
GPU_CLEAR = re.compile(rb" system-gpu pid=(\d{1,10}) clear=1x1 result=([01])"
                       rb"(?: lock-ms=(\d{1,20}) reply-ms=(\d{1,20}) status=(\d{1,10}))?(?= |$)")


def cpu_sample(line):
    match = CPU.fullmatch(line.rstrip())
    if match:
        return {key: int(value) for key, value in zip(CPU_FIELDS + HOST_FIELDS, match.groups()) if value is not None}


def record_cpu(cpu, pid, version, sample, line):
    """Keep the largest wall interval left after CPU and explicit waits, per exec."""
    images = cpu.setdefault(pid, {})
    old = images.get(version)
    images[version] = current = dict(sample, line=line)
    if not old or old["host"] != sample["host"]:
        return
    if "largestGap" in old:
        current["largestGap"] = old["largestGap"]
    # The remainder can include syscall latency, hard faults or preemption.
    # Overlapping emulation and translation timers must not be subtracted.
    keys = ("elapsed_ms", "process_cpu_ms", "wait_ms", "translation_ms", "interrupt_ms", "blocks")
    if "faults" in sample and "faults" in old:
        keys += ("faults", "read_bytes", "write_bytes", "other_ops")
    delta = {key: sample[key] - old[key] for key in keys}
    if min(delta.values()) < 0:
        return
    gap = delta["elapsed_ms"] - delta["process_cpu_ms"] - delta["wait_ms"]
    if gap > current.get("largestGap", {}).get("unaccounted_ms", 0):
        current["largestGap"] = dict(delta, unaccounted_ms=gap, startLine=old["line"], endLine=line)
        if "faults" in delta:
            current["largestGap"]["resident_change_kib"] = sample["resident_kib"] - old["resident_kib"]


def active_poll(m, number):
    sample = None
    scans, overdue, micros, wakes, watched, batches = map(int, m.groups()[:6])
    if scans and overdue <= scans and batches <= watched:
        sample = dict(scans=scans, overdue=overdue, pollUs=micros, wakes=wakes,
                         watched=watched, batches=batches, meanUs=round(micros / scans, 2),
                         line=number)
        if m[7] is not None:
            first, first_us, failed, extra, extra_us, missed, senders, once = map(int, m.groups()[6:])
            if first + extra == batches and failed <= first and missed <= extra and senders <= watched:
                sample.update(first=first, firstUs=first_us, firstFailed=failed,
                                 extra=extra, extraUs=extra_us, extraFailed=missed,
                                 senderQueries=senders, onceQueries=once)
    return sample


def add_trap(traps, m):
    end, trap, calls, total, peak = map(int, m.groups())
    if not calls or peak > total or not -(1 << 31) <= trap < 1 << 31:
        return
    cost = traps.setdefault(trap, dict(calls=0, totalUs=0, peakUs=0, peakEndMs=0))
    cost["calls"] += calls
    cost["totalUs"] += total
    if peak > cost["peakUs"]:
        cost.update(peakUs=peak, peakEndMs=end)


FIRST_CLOCK = re.compile(rb"metric-first-clock tick=(\d{1,20})")
SPAWN_FIELDS = ("open_us", "check_us", "prepare_us", "streams_us", "configure_us", "create_us", "publish_us")
CREATED = re.compile(rb"metric-spawn pid=(\d{1,10}) suspended=([01]) tick=(\d{1,20})"
                     + rb"(?: " + b" ".join(k.encode() + rb"=(\d{1,20})" for k in SPAWN_FIELDS) + rb")?")
# 24C69 places bundles inside Extensions. Keep the direct layout readable
# without counting embedded plug-ins or arbitrary intermediate directories.
MANIFEST = re.compile(rb"metric-plist tick=(\d{1,20}) path=(/Applications/[^/\r\n]+\.app|"
                      rb"/System/Library/ExtensionKit/(?:Extensions/)?[^/\r\n]+\.appex)/Info\.plist")


def workers(folder, milestones):
    lsd_samples, providers = {}, {}
    board_polls, foreground_polls = {}, {}
    identities, snapshots, cpu, loads, clears = set(), {}, {}, {}, {}
    for path in sorted((folder / "workers").glob("*.stderr.log")):
        pid = path.name.split(".")[0]
        if not pid.isdecimal():
            continue
        version = app = lsd = provider = None
        with path.open("rb") as stream:
            for number, line in enumerate(stream, 1):
                if line.startswith(b"system-image "):
                    match = IMAGE.fullmatch(line.rstrip().decode(errors="replace"))
                    version = int(match[5]) if match and match[1] == pid else None
                    app = lsd = provider = None
                    if version and match[2] == "1" and match[6] == "1" and match[7] in PROVIDERS:
                        provider = match[7]
                    if version and match[2] == "1" and match[6] == "1" and match[7] == SERVICES["com.apple.lsd"]:
                        lsd = lsd_samples.setdefault(pid, {}).setdefault(str(version), dict(traps={}))
                    if version and match.group(2, 3, 4) == ("1", "501", "501") and match[6] == "1":
                        if match[7] == TARGETS["com.apple.SpringBoard"]:
                            identities.add((int(pid), version))
                        app = APP_PATHS.get(match[7])
                elif version and line.startswith(b"metric-") and line.endswith(b"\n"):
                    if m := FIRST_CLOCK.fullmatch(line.rstrip(b"\r\n")):
                        milestones.setdefault(pid, {}).setdefault("firstTicks", {}).setdefault(str(version), int(m[1]))
                    elif lsd is not None and match.group(3, 4) == ("501", "501"):
                        if m := MANIFEST.fullmatch(line.rstrip(b"\r\n")):
                            key = "appTicks" if m[2].startswith(b"/Applications/") else "extensionTicks"
                            lsd.setdefault(key, {}).setdefault(m[2].decode(errors="replace"), int(m[1]))
                        elif line.rstrip(b"\r\n") == b"metric-plist limit-reached":
                            lsd["manifestLimitReached"] = True
                        elif line.rstrip(b"\r\n") == b"metric-plist allocation-failed":
                            lsd["manifestAllocationFailed"] = True
                elif provider and b" rename[128] " in line and provider == SERVICES["com.apple.containermanagerd"]:
                    if m := CONTAINER_MOVE.fullmatch(line):
                        entry = providers.setdefault(pid, {}).setdefault(str(version), dict(path=provider, traps={}))
                        moves = entry.setdefault("containerMoves", {})
                        result = moves.setdefault(m[1].decode(), dict(succeeded=0, failed=0, errnoCounts={}))
                        if m[2]:
                            code = str(int(m[2], 16))
                            errors = result["errnoCounts"]
                            errors[code] = errors.get(code, 0) + 1
                            result["failed"] += 1
                            result.setdefault("firstFailureLine", number)
                        else:
                            result["succeeded"] += 1
                elif provider and line.startswith(b"iUWPProviderRename "):
                    if m := PROVIDER_RENAME.fullmatch(line.rstrip()):
                        entry = providers.setdefault(pid, {}).setdefault(str(version), dict(path=provider, traps={}))
                        timing = entry.setdefault("renames", dict(calls=0, totals={}, peak={}))
                        timing["calls"] += 1
                        values = dict(zip(RENAME_FIELDS, map(int, m.groups())))
                        for key, value in values.items():
                            timing["totals"][key] = timing["totals"].get(key, 0) + value
                        if sum(values.values()) > timing["peak"].get("total_us", -1):
                            timing["peak"] = dict(values, total_us=sum(values.values()), line=number)
                elif provider and line.startswith(b"iUWPProviderTrap "):
                    if m := PROVIDER_TRAP.fullmatch(line.rstrip()):
                        entry = providers.setdefault(pid, {}).setdefault(str(version), dict(path=provider, traps={}))
                        add_trap(entry["traps"], m)
                elif lsd is not None and line.startswith(b"iUWPLsd"):
                    if m := LSD_TRAP.fullmatch(line.rstrip()):
                        add_trap(lsd["traps"], m)
                    elif m := LSD_BUDGET.fullmatch(line.rstrip()):
                        end, charged = map(int, m.groups())
                        if end > lsd.get("endMs", -1) and lsd.get("charged", 0) <= charged < 2**64:
                            lsd.update(endMs=end, charged=charged)
                elif app and line.startswith(b"iUWPForegroundPoll "):
                    if (m := FOREGROUND_POLL.fullmatch(line.rstrip())) and (sample := active_poll(m, number)):
                        foreground_polls.setdefault(pid, {})[str(version)] = dict(sample, bundle=app)
                elif version and line.startswith(b"iUWPSpringBoardPoll ") and (int(pid), version) in identities:
                    if (m := BOARD_POLL.fullmatch(line.rstrip())) and (sample := active_poll(m, number)):
                        board_polls.setdefault(pid, {})[str(version)] = sample
                elif line.startswith(b"iUWPBootPoll ") and (m := POLL.fullmatch(line.rstrip())):
                    keys = ("samples", "overdueIdle", "pollUs", "wakes", "stable", "unwatched", "backedOff", "registered", "extended")
                    snapshots[pid] = {key: int(n) for key, n in zip(keys, m.groups()) if n is not None}
                elif version and line.startswith(b"iUWPBootCpu ") and (sample := cpu_sample(line)):
                    record_cpu(cpu, pid, str(version), sample, number)
                elif version and line.startswith(b"iUWPWorkerLoad ") and (m := LOAD.fullmatch(line.rstrip())):
                    if m[1].decode() == pid and int(m[2]) == version and m[3] in (b"0", b"1"):
                        loads.setdefault(pid, {})[str(version)] = dict(zip(LOAD_FIELDS, map(int, m.groups())))
                elif version and b" system-gpu pid=" in line and (m := GPU_CLEAR.search(line.rstrip())):
                    if m[1].decode() == pid:
                        entry = clears.setdefault(pid, {}).setdefault(str(version), {"attempts": 0})
                        entry["attempts"] += 1
                        if entry["attempts"] == 1:
                            entry.update(line=number, result=int(m[2]))
                            if m[3]:
                                entry.update(lockMs=int(m[3]), replyMs=int(m[4]), status=int(m[5]))
    return identities, snapshots, cpu, loads, clears, board_polls, foreground_polls, lsd_samples, providers


def counts():
    return dict(spawns=0, fullTable=0, receives=0, springboardReceives=0)


def spawn_pressure(folder):
    manifest = folder / "phase5a.json"
    if not manifest.is_file():
        return None
    services = json.loads(manifest.read_text(encoding="utf-8-sig")).get("services", {})
    failures = {}
    for label, service in services.items():
        lines = [err["line"] for err in service.get("launchdErrors", [])
                 if "spawn" in err["text"].lower() and
                 re.search(r"\b(?:failed|error):?\s+35\b|Resource temporarily unavailable", err["text"], re.I)]
        if lines:
            failures[label] = dict(errorLines=lines, imageVerified=service.get("imageVerified", False))
    return failures


def add_server_poll(server_polls, m):
    pid, names, pending_names, wait, held, sender = map(int, m.groups())
    if not (0 < pid < 2**31 and 1024 <= names <= 1024 * 2048 and
            pending_names <= names and sender <= held and (pending_names or not sender)):
        return
    row = server_polls.setdefault(str(pid), dict(calls=0, names=0, pendingNames=0,
                                                waitUs=0, heldUs=0, senderUs=0))
    row["calls"] += 1024
    row["names"] += names
    row["pendingNames"] += pending_names
    row["waitUs"] += wait
    row["heldUs"] += held
    row["senderUs"] += sender


def analyze(folder):
    milestones = {}
    first_clock = None
    identities, snapshots, cpu, loads, clears, board_polls, foreground_polls, lsd_samples, providers = workers(folder, milestones)
    probe = None
    windows = {}
    init_traps = {}
    server_polls = {}
    dedicated = (folder / "boot-polls.log").is_file()
    if dedicated:
        with (folder / "boot-polls.log").open("rb") as polls:
            for line in polls:
                if m := SERVER_POLL.fullmatch(line.rstrip()):
                    add_server_poll(server_polls, m)
    init_poll = None
    previous = anchor = divisor = None
    pending = counts()
    with (folder / "startup.stderr.log").open("rb") as stream:
        for number, line in enumerate(stream, 1):
            if line.startswith(b"iUWPBootCpu ") and (sample := cpu_sample(line)):
                record_cpu(cpu, "1", "launchd", sample, number)
            elif not dedicated and (m := SERVER_POLL.fullmatch(line.rstrip())):
                add_server_poll(server_polls, m)
            elif m := INIT_POLL.fullmatch(line.rstrip()):
                init_poll = active_poll(m, number) or init_poll
            elif m := INIT_TRAP.fullmatch(line.rstrip()):
                add_trap(init_traps, m)
            elif m := GPU_PROBE.fullmatch(line.rstrip()):
                probe = dict(result=int(m[1]), elapsedMs=int(m[2]), line=number)
            elif m := DIVISOR.match(line):
                if previous is not None and divisor != int(m[1]):
                    raise ValueError("clock divisor changed")
                divisor = int(m[1])
            elif line.startswith(b"metric-") and line.endswith(b"\n"):
                if (m := FIRST_CLOCK.fullmatch(line.rstrip(b"\r\n"))) and first_clock is None:
                    first_clock = int(m[1])
                elif m := CREATED.fullmatch(line.rstrip(b"\r\n")):
                    spawn = dict(tick=int(m[3]), suspended=m[2] == b"1")
                    if m[4] is not None:
                        spawn["stages"] = dict(zip(SPAWN_FIELDS, map(int, m.groups()[3:])))
                    milestones.setdefault(m[1].decode(), {}).setdefault("spawns", []).append(spawn)
            elif m := TICK.fullmatch(line.rstrip()):
                tick = int(m[1], 16)
                if not divisor or (previous is not None and tick < previous):
                    raise ValueError("invalid launchd clock")
                if previous is None:
                    anchor = previous = tick
                    continue
                start = (previous - anchor) * divisor // (24_000_000 * 20) * 20
                row = windows.setdefault(start, dict(**counts(), ticks=0, spawnWindowTicks=0))
                row["ticks"] += tick - previous
                if pending["spawns"]:
                    row["spawnWindowTicks"] += tick - previous
                for key, value in pending.items():
                    row[key] += value
                previous, pending = tick, counts()
            elif previous is not None:
                pending["spawns"] += bool(SPAWN.match(line))
                if b"child-table-full=" in line and line.startswith(b"pc=") and FULL.search(line):
                    pending["fullTable"] += 1
                if b"ipc=recv " in line:
                    for pid, version in RX.findall(line):
                        pending["receives"] += 1
                        pending["springboardReceives"] += (int(pid), int(version)) in identities
    for row in windows.values():
        for key, name in (("ticks", "seconds"), ("spawnWindowTicks", "spawnUpperSeconds")):
            row[name] = round(row.pop(key) * divisor / 24_000_000, 6)
    return dict(scope="Probe gaps grouped by start. Spawn bounds include other work. Receives indicate staging. "
                      "Last cumulative poll sample per worker only. Missing samples do not imply zero polls.",
                divisor=divisor, windows=windows, afterLastProbe=pending,
                launchdFirstTick=first_clock, workerMilestones=milestones,
                milestoneScope="Diagnostic guest ticks at 24 MHz. Multiply deltas by divisor for host seconds. "
                               "Spawns mark successful return, manifests mark opens only. No acceptance inference.",
                launchServices=lsd_samples, indexProviders=providers,
                launchServicesScope="Per image, cumulative instruction charges and sampled trap durations "
                                    "in wall time including preemption. Excludes unsampled tail.",
                renameScope="Successful provider rename calls only. Source and target include lookup, commit covers "
                            "the NT call, cleanup includes handle release, flush covers the trace. Includes preemption.",
                initPoll=init_poll, initTraps=init_traps, springBoardPolls=board_polls,
                foregroundPolls=foreground_polls, serverPolls=server_polls,
                serverPollScope="Complete 1024-call windows by PID across exec. Lock wait and held time "
                                "exclude pipe transport. Sender checks are included in held time.",
                initTrapScope="Completed launchd invokes in sampled intervals only. Wall time includes host "
                              "preemption and trace output. Peak timestamp is the sample end.",
                spawnPressure=spawn_pressure(folder),
                pressureScope="Recent launchd spawn errors only. Table exhaustion is counted independently. "
                              "An image may have been verified on a different attempt.",
                springboardIdentities=sorted(identities), pollSamples=snapshots,
                gpuProbe=probe, firstWorkerClears=clears,
                gpuScope="Host readback and first 1x1 clear per guest image are separate from frame acceptance.",
                workerLoads=loads, loadScope="Microseconds. Creation age includes suspension. Preparation and "
                "initial image loading are only measured on the first image, not exec replacements.",
                cpuSamples=cpu, cpuScope="Last complete sample by PID and image version. Host process CPU "
                "includes earlier execs. Elapsed and overlapping phase times include preemption and waits.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    print(json.dumps(analyze(parser.parse_args().folder), indent=2))
