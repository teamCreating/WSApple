"""Summarize WSM Mach waits at the cut-off of one phase5a evidence directory.

Usage: python boot_ipc_waits.py build/phase5a-all-46 [--reference build/phase5a-battery-06]
Reads archived logs, optional phase5a.json and optional firmware launchd.plist. No global clock is
assumed. All port names, message IDs and Mach results are hexadecimal strings.
"""
import argparse
import json
import plistlib
import re
from collections import Counter, defaultdict, deque
from pathlib import Path

IMAGE = re.compile(r"system-image pid=(\d+).*?\bversion=(\d+).*?\bpath=(.*)")
TASK = re.compile(r"ipc=boot-adopt port=\w+ task=(\d+)")
MACH = re.compile(r"mach_msg2_trap\[-47\] [0-9a-f]+ ((?:[0-9a-f]+ ){5})")
WAIT = re.compile(r" -> waiting thread=(\d+)")
WAKE = re.compile(r"resumed thread=(\d+) -> (\S+)")
SEND = re.compile(r"ipc=(send(?:-wait)?) port=(\w+) id=(\w+) size=(\d+)(?: kr=([0-9a-f]+))?(?: reply=([0-9a-f]+))?")
RECV = re.compile(r"ipc=recv port=(\w+) id=(\w+) size=(\d+) kr=0 sender=(\d+)"
                  r"(?: +audit-pid=(\d+) audit-uid=\d+ audit-gid=\d+ audit-version=(\d+))?")
DELIVER = re.compile(r"ipc=deliver port=(\w+) id=(\w+) size=(\d+) sender=(\d+) reply=(\w+)")
DESTRUCT = re.compile(rb"pc=[0-9a-f]+ _kernelrpc_mach_port_destruct_trap\[-25\] [0-9a-f]+ "
                      rb"([0-9a-f]+) [0-9a-f]+ [0-9a-f]+ -> 0\s*$")
DEALLOCATE = re.compile(rb"pc=[0-9a-f]+ _kernelrpc_mach_port_deallocate_trap\[-18\] 103 "
                        rb"([0-9a-f]+) -> 0\s*$")
TERMINATE = re.compile(rb"pc=[0-9a-f]+ terminate_with_payload\[520\] ([0-9a-f]+) ([0-9a-f]+) "
                       rb"([0-9a-f]+)(?: [0-9a-f]+){4} -> 0\s*$")
NOTICE = re.compile(r"ipc=(no-senders|send-possible|port-destroyed|reply-abandoned) port=(\w+)(?: target=(\w+))?")
CONNECTION = re.compile(r"ipc=connection-port name=([0-9a-f]+) listener=([0-9a-f]+) bound=([01])\b")
LOOKUP = re.compile(r"boot-lookup=(\S+)")
SYSCALL = re.compile(r"pc=\w+ (\w+)\[")
# iNT/src/ipc/ports.hpp notify(), finishOnce() and poll().
NOTIFY_IDS = {"41": "port-deleted", "42": "send-possible", "45": "port-destroyed",
              "46": "no-senders", "47": "send-once", "48": "dead-name"}


def packed(line):
    """a[3] = local:remote, a[5] = receive-name:descriptor-count."""
    match = MACH.search(line)
    if not match:
        return 0, None, None, None
    options, _, ports, _, receive = (int(x, 16) for x in match[1].split())
    return (options, format(ports & 0xffffffff, "x"), format(ports >> 32, "x"),
            format(receive >> 32, "x") if options & 2 else None)


class Process:
    def __init__(self, pid, path, roles, reference_keys=()):
        self.pid, self.path, self.roles = pid, path, roles
        self.name = "launchd" if pid == 1 else None
        self.image_path = None
        self.reference_keys = reference_keys
        self.completed = defaultdict(list)
        self.version = 1 if pid == 1 else None
        self.task = None
        self.lines = 0
        self.waits = {}
        self.split = {}
        self.deferred = defaultdict(deque)
        self.history = defaultdict(Counter)
        self.samples = defaultdict(list)
        self.notices = Counter()
        self.last_notices = {}
        self.notice_wakes = []
        self.wakes = Counter()
        self.sends = Counter()
        self.sent_ports = defaultdict(list)
        self.destructs = defaultdict(list)
        self.deallocations = defaultdict(list)
        self.terminations = []
        self.received = defaultdict(list)
        self.staged = defaultdict(deque)
        self.deliveries = 0
        self.orphaned = 0
        self.lookups = {}
        self.last_lookup = None
        self.listeners = {}
        self.endpoint_bindings = {}
        self.handshakes = []
        self.display_lists = {}
        self.diagnostic = None
        self.last_unsupported = None

    def parse(self):
        with self.path.open("rb") as stream:
            for n, raw in enumerate(stream, 1):
                self.lines = n
                if self.pid != 1:
                    if raw.startswith(b"system child: "):
                        kind = next((label for marker, label in (
                            (b"profile not found", "missingProfile"),
                            (b"setiopolicy_np", "ioPolicyAssertion"),
                            (b"UC_ERR_WRITE_UNMAPPED", "unmappedWrite"),
                            (b"unexpected ARM64 exception 7", "arm64Exception7"),
                            (b"guest abort", "guestAbort"),
                        ) if marker in raw), "other")
                        self.diagnostic = dict(line=n, kind=kind, lastUnsupported=self.last_unsupported)
                    elif b"-> errno " in raw and (failed := re.match(
                            rb"pc=[0-9a-f]+ ([a-zA-Z0-9_]+)\[\d+\].* -> errno (4e|2d)\s*$", raw)):
                        self.last_unsupported = dict(line=n, syscall=failed[1].decode(), errno=int(failed[2], 16))
                if b"mach_port_destruct_trap" in raw and (destroy := DESTRUCT.match(raw)):
                    self.destructs[self.version, destroy[1].decode()].append(n)
                if b"mach_port_deallocate_trap" in raw and (drop := DEALLOCATE.match(raw)):
                    self.deallocations[self.version, drop[1].decode()].append(n)
                if b"terminate_with_payload" in raw and (call := TERMINATE.match(raw)):
                    self.terminations.append(dict(callerPid=self.pid, callerVersion=self.version, line=n,
                                                  targetPid=int(call[1], 16), namespace=call[2].decode(),
                                                  code=call[3].decode()))
                if not (b"ipc=" in raw or b"waiting thread=" in raw or b"resumed thread=" in raw
                        or b"system-image pid=" in raw or (self.split and b"mach_msg2_trap" in raw)):
                    continue
                line = raw.decode("utf-8", "replace").rstrip()
                if "system-image" in line and (m := IMAGE.search(line)) and int(m[1]) == self.pid:
                    # xpcproxy exec resets thread and port namespaces.
                    self.version, self.name = int(m[2]), m[3].rsplit("/", 1)[-1]
                    self.image_path = m[3]
                    self.diagnostic = self.last_unsupported = None
                    self.last_lookup = None
                    self.listeners.clear()
                    self.endpoint_bindings.clear()
                    self.split.clear()
                    self.waits.clear()
                    self.deferred.clear()
                    self.staged.clear()
                if "boot-adopt" in line and (m := TASK.search(line)):
                    self.task = int(m[1])
                if "boot-lookup=" in line and (match := LOOKUP.search(line)):
                    name = match[1]
                    self.last_lookup = dict(line=n, service=name)
                    key = self.version, name
                    row = self.lookups.setdefault(key, dict(version=self.version, service=name, firstLine=n, count=0))
                    row.update(lastLine=n, count=row["count"] + 1)
                if "ipc=connection-port " in line and (match := CONNECTION.search(line)):
                    endpoint, listener, bound = match.groups()
                    self.endpoint_bindings[endpoint] = n
                    if bound == "1":
                        self.listeners[listener] = (n, endpoint, self.last_lookup)
                    else:
                        self.listeners.pop(listener, None)
                self.events(n, line)

    def note(self, n, kind, port, target=None):
        if kind == "send-possible":
            for item in reversed(self.handshakes):
                if item["version"] == self.version and item["listener"] == port:
                    item.setdefault("nextWritableLine", n)
                    break
        self.notices[kind] += 1
        self.last_notices[port] = dict(line=n, kind=kind, port=port, target=target)
        if target:
            self.last_notices[target] = self.last_notices[port]
        for wait in self.waits.values():
            if wait["receive"] and wait["receive"] == (target or port):
                wait["notification"] = self.last_notices[port]
        if kind in ("port-destroyed", "reply-abandoned"):
            self.split.pop(port, None)

    def events(self, n, line):
        options, remote, local, receive = packed(line)
        request = None
        for m in SEND.finditer(line):
            kind, port, mid, size, kr, reply = m.groups()
            key = port, mid, int(size)
            if kind == "send":
                if mid == "77303074" and size == "52" and kr is not None:
                    item = dict(version=self.version, line=n, listener=port, kr=kr)
                    if port in self.listeners:
                        line_no, endpoint, lookup = self.listeners[port]
                        item.update(bindingLine=line_no, endpoint=endpoint)
                        if lookup and n - lookup["line"] <= 120:
                            item["nearbyLookup"] = lookup
                    self.handshakes.append(item)
                if kr != "0":
                    if self.deferred.get(key):
                        self.deferred[key].popleft()["sendError"] = kr
                    continue
                self.sends[self.version, mid, int(size)] += 1
                self.sent_ports[self.version, port].append((n, mid, int(size)))
                if not (options & 1) and self.deferred.get(key):
                    self.deferred[key].popleft()["sentLine"] = n
                    continue
            if not options & 1 or remote != port:
                continue
            request = dict(line=n, destination=port, id=mid, size=int(size),
                           reply=reply or local, sentLine=n if kind == "send" else None)
            if lookup := LOOKUP.search(line):
                request["lookup"] = lookup[1]
            if kind == "send-wait":
                self.deferred[key].append(request)
            if request["reply"] not in (None, "0") and not options & 2:
                self.split[request["reply"]] = request
        if options & 2 and not options & 1:
            # Split XPC send + receive. The receive call repeats the destination
            # as its sync-wait hint. Never pair on the reply port alone.
            prev = self.split.pop(receive, None)
            if prev and prev["destination"] == remote:
                request = prev
        if m := WAIT.search(line):
            thread = int(m[1])
            syscall = SYSCALL.search(line)
            self.waits[thread] = dict(line=n, thread=thread, syscall=syscall[1] if syscall else None,
                                      receive=receive, request=request)
            # A failed XPC handshake can leave a receive-only trap with no
            # successful split send. Preserve its remote hint separately.
            # Do not turn a listener or an unsuccessful send into an RPC.
            if request is None and options & 2 and not options & 1 and remote not in (None, "0"):
                self.waits[thread]["receiveRemote"] = remote
        for m in NOTICE.finditer(line):
            self.note(n, *m.groups())
        for m in RECV.finditer(line):
            port, mid, size, task, pid, version = m.groups()
            size, task = int(size), int(task)
            if not task and mid in NOTIFY_IDS:
                self.note(n, NOTIFY_IDS[mid], port)
            if not pid or pid == "0":
                self.orphaned += 1
                continue
            pid, version = int(pid), int(version)
            if mid == "9d8c":
                key = self.version, pid, version
                row = self.display_lists.setdefault(key, dict(version=self.version, senderPid=pid,
                    senderVersion=version, firstLine=n, sizes=Counter(), returnCodes=Counter()))
                row["lastLine"] = n
                row["sizes"][size] += 1
                if size == 36 and (code := re.match(r" +display-list-kr=(-?\d+)\b", line[m.end():])):
                    row["returnCodes"][int(code[1])] += 1
                if size == 56:
                    row.setdefault("firstLongReplyLine", n)
            event = dict(line=n, port=port, task=task, version=self.version)
            self.received[pid, version, mid, size].append(event)
            self.staged[port, mid, size, task].append(event)
            for wait in self.waits.values():
                if wait["receive"] == port and wait.get("request") and "replyStage" not in wait:
                    wait["replyStage"] = dict(line=n, auditPid=pid, auditVersion=version,
                                              senderTask=task, id=mid, size=size)
            self.split.pop(port, None)
        for m in DELIVER.finditer(line):
            port, mid, size, task, reply = m.groups()
            self.deliveries += 1
            queue = self.staged.get((port, mid, int(size), int(task)))
            if queue:
                queue.popleft().update(deliveryLine=n, translatedReply=reply)
        for m in WAKE.finditer(line):
            thread, result = int(m[1]), m[2]
            wait = self.waits.pop(thread, None)
            if not wait:
                continue
            self.wakes[result] += 1
            if "notification" in wait and len(self.notice_wakes) < 10:
                self.notice_wakes.append(dict(notification=wait["notification"], waitLine=wait["line"],
                                              thread=thread, wakeLine=n, result=result))
            req, response = wait["request"], wait.get("replyStage")
            if not req or not response or req["reply"] != wait["receive"]:
                continue
            if (self.reference_keys and result == "0" and req["sentLine"] and "notification" not in wait
                    and (self.image_path, req["id"], req["size"]) in self.reference_keys):
                self.completed[self.version, req["id"], req["size"]].append(
                    dict(requestLine=req["line"], wakeLine=n, **response))
            key = self.version, req["destination"], req["id"]
            self.history[key][response["auditPid"]] += 1
            samples = self.samples[key]
            if len(samples) < 12:
                samples.append(dict(requestLine=req["line"], requestSize=req["size"], **response,
                                    wakeLine=n, result=result))

    def summary(self):
        others = []
        for wait in self.waits.values():
            if wait["request"]:
                continue
            row = dict(wait)
            others.append(row)
            if not (remote := wait.get("receiveRemote")):
                continue
            for handshake in reversed(self.handshakes):
                if handshake["version"] != self.version or handshake.get("endpoint") != remote:
                    continue
                # Only the latest handshake for this binding can describe
                # the cut-off. A subsequent retry may have succeeded.
                binding = self.listeners.get(handshake["listener"])
                if (binding and binding[:2] == (handshake["bindingLine"], remote)
                        and self.endpoint_bindings.get(remote) == binding[0]
                        and handshake["line"] < wait["line"] and handshake["kr"] == "10000004"):
                    row["timedOutHandshakeLine"] = handshake["line"]
                break
        return dict(pid=self.pid, image=self.name, roles=self.roles, version=self.version,
                    task=self.task, lines=self.lines, wakeResults=dict(self.wakes),
                    notifications=dict(self.notices), notificationWakeSamples=self.notice_wakes,
                    xpcHandshakes=self.handshakes,
                    displayListReplies=list(self.display_lists.values()), deliveryEvents=self.deliveries,
                    receivesWithoutAuditPid=self.orphaned,
                    otherWaits=others)


def identify(proc, request, processes, index):
    """Use independent observations. Repeated signatures are not unique receipts."""
    sig = proc.version, request["id"], request["size"]
    sent = proc.sends[sig]
    key = proc.version, request["destination"], request["id"]
    history = proc.history[key]
    evidence = dict(sent=sent, priorReplyStages=dict(history))
    if proc.samples[key]:
        evidence["firstReply"] = proc.samples[key][0]
    candidates = []
    for peer, event in index.get((proc.pid, *sig), []):
        if proc.task is not None and proc.task != event["task"]:
            continue
        candidates.append((peer, event))
    staged = Counter(pid for pid, _ in candidates)
    evidence.update(staged=len(candidates), stagedByPid=dict(staged))
    possible = set(staged) | set(history)
    evidence["candidatePids"] = sorted(possible)
    if len(possible) == 1 and (history or sent == len(candidates) == 1):
        evidence["peerPid"] = possible.pop()
    if sent == len(candidates) == 1 and request["sentLine"] is not None:
        peer, event = candidates[0]
        evidence["uniqueStage"] = dict(pid=peer, **event)
        # A connection's receive name and the transferred send-once name
        # have independent lifetimes. Never infer a reply from destruction.
        if "deliveryLine" in event:
            destroyed = processes[peer].destructs.get((event["version"], event["port"]), ())
            later = next((n for n in destroyed if n > event["deliveryLine"]), None)
            if later is not None:
                evidence["receiveNameDestructLine"] = later
        if translated := event.get("translatedReply"):
            if translated != "0":
                replies = processes[peer].sent_ports.get((event["version"], translated), [])
                evidence["translatedReplySends"] = [
                    dict(line=n, id=mid, size=size) for n, mid, size in replies if n >= event["deliveryLine"]]
                drops = processes[peer].deallocations.get((event["version"], translated), ())
                later = next((n for n in drops if n > event["deliveryLine"]), None)
                if later is not None:
                    evidence["translatedReplyDeallocateLine"] = later
    return evidence


def read_run(root, reference_keys=()):
    root = Path(root)
    roles = defaultdict(list)
    manifest = root / "phase5a.json"
    if manifest.exists():
        for role, info in json.loads(manifest.read_text(encoding="utf-8-sig")).get("services", {}).items():
            for attempt in info.get("attempts", []):
                if attempt.get("pid"):
                    roles[int(attempt["pid"])].append(role)
    paths = {int(f.name.split(".")[0]): f for f in (root / "workers").glob("*.stderr.log")
             if f.name.split(".")[0].isdigit()}
    startup = root / "startup.stderr.log"
    if startup.exists():
        paths[1] = startup
    if not paths:
        raise ValueError("No startup.stderr.log or workers/<pid>.stderr.log found")
    processes, index = {}, defaultdict(list)
    for pid, path in sorted(paths.items()):
        proc = processes[pid] = Process(pid, path, roles[pid], reference_keys)
        proc.parse()
        for signature, events in proc.received.items():
            index[signature].extend((pid, event) for event in events)
    return processes, index


def reference_peer(reference, source_path, request, current, baseline, index):
    """Require all reference sends to have consistent, audited receipts and wakes."""
    mid, size = request["id"], request["size"]
    senders = [p for p in baseline.values() if p.image_path == source_path]
    if len(senders) != 1:
        return
    sender = senders[0]
    key = sender.version, mid, size
    replies = sender.completed.get(key, [])
    receipts = index.get((sender.pid, *key), [])
    if not replies or len(replies) != sender.sends[key] or len(replies) != len(receipts):
        return
    reply = replies[0]
    target = baseline.get(reply["auditPid"])
    if not target or any(r["auditPid"] != target.pid or r["auditVersion"] != target.version
                         or r["id"] != reply["id"] or (target.task is not None and r["senderTask"] != target.task)
                         for r in replies):
        return
    if any(pid != target.pid or e["version"] != target.version
           or (sender.task is not None and e["task"] != sender.task) for pid, e in receipts):
        return
    # PID 1 is the boot supervisor. Workers must match full executable
    # paths, plus the launchd label when known. Never translate port names.
    if target.pid == 1:
        matches = [current[1]] if 1 in current else []
        role = "launchd"
    elif target.image_path and len(target.roles) <= 1:
        role = target.roles[0] if target.roles else None
        matches = [p for p in current.values() if p.image_path == target.image_path
                   and (role is None or p.roles == [role])]
    else:
        return
    if len(matches) != 1:
        return
    peer = matches[0]
    return dict(source="reference_only", confidence="repeated" if len(replies) > 1 else "single_sample",
                peerPid=peer.pid, role=role or peer.name, peerImage=peer.image_path,
                signature=dict(senderImage=source_path, id=mid, size=size),
                reference=dict(evidence=Path(reference).name, senderPid=sender.pid, peerPid=target.pid,
                               matchedCount=len(replies), firstRequestLine=reply["requestLine"],
                               firstStageLine=receipts[0][1]["line"], firstReplyLine=reply["line"],
                               firstWakeLine=reply["wakeLine"], replyId=reply["id"]))


def add_reference(report, processes, reference):
    # Generic XPC envelope IDs cannot identify a service by message size.
    unknown = [w for w in report["pending"] if w["status"] == "no_audited_reply_observed"
               and not w["peer"]["candidatePids"] and processes[w["pid"]].image_path
               and w["request"]["id"] not in ("10000000", "20000000", "40000000", "77303074")]
    keys = {(processes[w["pid"]].image_path, w["request"]["id"], w["request"]["size"]) for w in unknown}
    baseline, index = read_run(reference, keys)
    for wait in unknown:
        source = processes[wait["pid"]]
        peer = reference_peer(reference, source.image_path, wait["request"], processes, baseline, index)
        if peer:
            wait["referencePeer"] = peer
    report["referenceEvidence"] = Path(reference).name
    report["springBoardReferenceChains"] = [
        chain for chain in candidate_chains(report["springBoard"], report["pending"], True)
        if chain not in report["springBoardCandidateChains"]]
    report["limits"].append(
        "Reference chains include inferred edges. Sample counts describe the reference only, "
        "not delivery or a verified receiver in this run. Generic XPC envelopes are excluded.")


ROUTE = re.compile(rb"iUWPBootRoute stage=(enqueue|dequeue|discard) seq=(\d+) id=([0-9a-f]+) "
                   rb"from=(\d+)/(\d+) to=(\d+)/(\d+) transit=([01])(?: size=(\d+) reply_to=(\d+))?"
                   rb"(?: hops=(\d+) carrier=(\d+)/(\d+))?(?: host_us=(\d+))?")


def kernel_routes(root):
    """Pair WSM observations by serial, never by a reused local port name."""
    path = root / "boot-routes.log"
    if not path.is_file():
        path = root / "startup.stderr.log"
    if not path.is_file():
        return []
    routes = {}
    with path.open("rb") as stream:
        for line in stream:
            if not line.startswith(b"iUWPBootRoute "):
                continue
            if not (m := ROUTE.fullmatch(line.rstrip())):
                continue
            stage = m[1].decode()
            key = (int(m[2]), m[3].decode(), int(m[4]), int(m[5]))
            route = routes.setdefault(key, dict(sequence=key[0], id=key[1], senderPid=key[2],
                                                senderVersion=key[3]))
            if m[9]:
                route["size"] = int(m[9])
                route["replyTo"] = int(m[10]) or None
            route[stage] = dict(pid=int(m[6]) or None, version=int(m[7]) or None,
                                inTransit=m[8] == b"1")
            if m[14]:
                route[stage]["hostUs"] = int(m[14])
            if m[11] and m[8] == b"1":
                route[stage].update(hops=int(m[11]), carrierPid=int(m[12]) or None,
                                    carrierVersion=int(m[13]) or None)
    ordered = [routes[key] for key in sorted(routes)]
    by_serial = {r["sequence"]: r for r in ordered}
    for response in ordered:
        if request := by_serial.get(response.get("replyTo")):
            request.setdefault("replySequences", []).append(response["sequence"])
    for request in ordered:
        replies = request.get("replySequences", ())
        if len(replies) != 1:
            continue
        response = by_serial[replies[0]]
        # Only measure complete, chronologically valid header reply grants.
        # A transferred right can be answered by a different task.
        stamps = [row.get(stage, {}).get("hostUs") for row in (request, response)
                  for stage in ("enqueue", "dequeue")]
        if None not in stamps and stamps == sorted(stamps):
            sent, read, answered, received = stamps
            request["timingUs"] = dict(requestQueue=read - sent, service=answered - read,
                                       replyQueue=received - answered, total=received - sent)
    return ordered


def rpc_progress(routes):
    """Summarize only explicit header reply grants, including truncated traces."""
    counts = defaultdict(Counter)
    by_serial = {r["sequence"]: r for r in routes}
    for request in routes:
        # The selected legacy response (+100) can also be logged without
        # a direct grant. Its missing serial does not make it a new RPC.
        if request.get("replyTo") or "size" not in request or request["id"] == "5b91d9":
            continue
        if "discard" in request:
            stage = "discarded"
        elif request.get("replySequences"):
            reply = by_serial[request["replySequences"][0]]
            stage = ("replyDiscarded" if "discard" in reply else
                     "replyDequeued" if "dequeue" in reply else "replyEnqueued")
        elif "dequeue" in request:
            stage = "dequeuedWithoutObservedReply"
        else:
            stage = "enqueueOnly"
        request["progress"] = stage
        counts[request["senderPid"]][stage] += 1
    return {pid: dict(row) for pid, row in counts.items()}


def rpc_peers(routes, processes):
    """Use the actual reader when known, keeping enqueue-only owners separate."""
    def endpoint(pid, version):
        proc = processes.get(pid)
        return dict(pid=pid, version=version,
                    image=proc.name if proc and proc.version == version else None)

    groups = {}
    for request in routes:
        if "progress" not in request:
            continue
        observed = next((key for key in ("dequeue", "discard", "enqueue") if key in request), None)
        if not observed:
            continue
        owner = request[observed]
        caller = request["senderPid"], request["senderVersion"]
        peer = owner["pid"], owner["version"]
        carrier = owner.get("carrierPid"), owner.get("carrierVersion")
        key = caller, peer, observed, owner["inTransit"], carrier
        if key not in groups:
            groups[key] = dict(caller=endpoint(*caller), peer=endpoint(*peer), observedAt=observed,
                               inTransit=owner["inTransit"], counts=Counter(), incomplete=[])
            if carrier[0]:
                groups[key]["carrier"] = endpoint(*carrier)
        group = groups[key]
        group["counts"][request["progress"]] += 1
        if timing := request.get("timingUs"):
            group["timedReplies"] = group.get("timedReplies", 0) + 1
            if "slowest" not in group or timing["total"] > group["slowest"]["timingUs"]["total"]:
                group["slowest"] = dict(sequence=request["sequence"], timingUs=timing)
        if request["progress"] != "replyDequeued":
            group["incomplete"].append(request["sequence"])
    return list(groups.values())


def lookup_providers(processes, sysroot):
    """Keep registration, attempted launches and observed RPC readers distinct."""
    with (Path(sysroot) / "System/Library/xpc/launchd.plist").open("rb") as stream:
        database = plistlib.load(stream)
    jobs = database.get("LaunchDaemons") if isinstance(database, dict) else None
    if not isinstance(jobs, dict):
        raise ValueError("Missing LaunchDaemons dictionary")
    labels = defaultdict(set)
    for job in jobs.values():
        if not isinstance(job, dict) or not isinstance(job.get("MachServices"), dict):
            continue
        label = job.get("Label")
        if isinstance(label, str) and label:
            for name in job["MachServices"]:
                labels[name].add(label)
    attempts = defaultdict(list)
    for pid, proc in processes.items():
        for label in proc.roles:
            attempts[label].append(pid)
    return [dict(pid=pid, **lookup, providers=[
                dict(label=label, attemptedPids=sorted(set(attempts[label])))
                for label in sorted(labels[lookup["service"]])])
            for pid, proc in processes.items() for lookup in proc.lookups.values()]


def analyze(root, reference=None, sysroot=None):
    root = Path(root)
    processes, index = read_run(root)
    pending, summaries, board, targets = [], [], [], Counter()
    for pid, proc in processes.items():
        summaries.append(proc.summary())
        for wait in proc.waits.values():
            req = wait["request"]
            if not req:
                continue
            if req.get("sendError"):
                status = "send_error"
            elif not req["sentLine"]:
                status = "send_pending"
            elif wait.get("notification", {}).get("kind") in ("reply-abandoned", "send-once", "dead-name"):
                status = "notification_without_wake"
            elif wait.get("replyStage"):
                status = "reply_staged_without_wake"
            elif wait["receive"] == req["reply"] and req["reply"] not in (None, "0"):
                status = "no_audited_reply_observed"
            else:
                status = "no_matching_receive"
            evidence = identify(proc, req, processes, index)
            notices = [e for port, e in proc.last_notices.items()
                       if port in (req["reply"], req["destination"]) and e["line"] >= req["line"]
                       and (port == e["port"] or e["port"] not in (req["reply"], req["destination"]))]
            pending.append(dict(pid=pid, image=proc.name, **wait, status=status, peer=evidence,
                                relatedNotifications=notices))
            if status == "no_audited_reply_observed":
                targets[evidence.get("peerPid", "unknown")] += 1
        if proc.name == "SpringBoard" or "com.apple.SpringBoard" in proc.roles:
            groups = [dict(destination=port, id=mid, peerStages=dict(counts),
                           firstResponses=proc.samples[version, port, mid])
                      for (version, port, mid), counts in proc.history.items() if version == proc.version]
            board.append(dict(pid=pid, exchanges=groups))
    routes = kernel_routes(root)
    diagnostics = defaultdict(list)
    for proc in processes.values():
        if proc.diagnostic:
            diagnostics[proc.diagnostic["kind"]].append(dict(
                pid=proc.pid, version=proc.version, image=proc.name, roles=proc.roles,
                line=proc.diagnostic["line"], lastUnsupported=proc.diagnostic["lastUnsupported"]))
    progress = rpc_progress(routes)
    report = dict(evidence=root.name, processes=summaries, springBoard=board, pending=pending,
                  workerDiagnostics=dict(diagnostics),
                  terminationCalls=[call for proc in processes.values() for call in proc.terminations],
                  kernelRoutes=routes, rpcProgress=progress, rpcPeers=rpc_peers(routes, processes),
                  unansweredByCandidatePid=dict(targets), springBoardCandidateChains=candidate_chains(board, pending),
                  limits=[
                    "Successful terminate_with_payload calls identify a target PID only. Check launchd for exit.",
                    "receiveNameDestructLine matches a local name in the same image. Names can be reused.",
                    "translatedReplyDeallocateLine records a local name only. A drop cannot establish why a reply is absent.",
                    "XPC handshake results are local sends. A nearby lookup is context only, not proof of service identity.",
                    "A receiveRemote matching a timed-out handshake endpoint is context only, not an audited RPC.",
                    "One final worker diagnostic per PID. A prior unsupported syscall need not be its cause.",
                    "Kernel sequence joins enqueue and dequeue only. Ownership can move. Missing stages are unknown.",
                    "Carrier owns the outer transfer queue at observation time. It need not receive the RPC.",
                    "Dequeue does not prove guest delivery. A reply ID alone cannot identify the original request.",
                    "replyTo comes from a direct send-once grant. Forwarding and missing trace lines can hide replies.",
                    "Trace cut-off, not proof of deadlock. Chains join process-level waits, not causal threads.",
                    "Ports are local hex names. Sender is a session task, audit-pid a guest PID. Lines are per file.",
                    "A peer is inferred from prior audited reply-port traffic and/or caller PID, version, ID and size.",
                    "recv is staging only. deliver is optional. Repeated signatures and queue order can be ambiguous.",
                    "Only pending thread waits paired with mach_msg2 sends are requests. Other waits include idle listeners.",
                    "Wake result 10004004 is MACH_RCV_TOO_LARGE. A staged message need not have reached guest code."
                  ])
    if sysroot is not None:
        try:
            report["firmwareLookups"] = lookup_providers(processes, sysroot)
            report["limits"].append("MachServices labels and launch attempts do not establish receipt or liveness.")
        except (OSError, ValueError, plistlib.InvalidFileException) as error:
            report["firmwareLookupError"] = str(error)
    if reference is not None:
        if root.resolve() == Path(reference).resolve():
            raise ValueError("Reference and current evidence must be different directories")
        try:
            add_reference(report, processes, reference)
        except (OSError, ValueError) as error:
            # A missing or partial reference must not hide current waits.
            report["referenceError"] = str(error)
    return report


def candidate_chains(board, pending, include_reference=False):
    edges = defaultdict(set)
    for wait in pending:
        if wait["status"] != "no_audited_reply_observed":
            continue
        peer = wait["peer"].get("peerPid")
        if peer is None and include_reference:
            peer = wait.get("referencePeer", {}).get("peerPid")
        if peer is not None:
            edges[wait["pid"]].add(peer)
    chains = []
    for sb in board:
        stack = [[sb["pid"]]]
        while stack:
            chain = stack.pop()
            peers = edges[chain[-1]]
            if not peers and len(chain) > 1:
                chains.append(chain)
            for peer in sorted(peers):
                if peer in chain or len(chain) >= 6:
                    chains.append(chain + [peer])
                else:
                    stack.append(chain + [peer])
    return chains


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("evidence", type=Path)
    parser.add_argument("--reference", type=Path, help="Optional completed baseline run")
    parser.add_argument("--sysroot", type=Path, help="Matching firmware root for MachServices labels")
    args = parser.parse_args()
    try:
        print(json.dumps(analyze(args.evidence, args.reference, args.sysroot), indent=2))
    except (OSError, ValueError) as error:
        parser.error(str(error))
