# SPDX-License-Identifier: GPL-3.0-or-later
"""Collect iOS Phase 5A boot evidence. A verified image does not prove service readiness or UI."""
import argparse
from contextlib import contextmanager
from datetime import datetime
from hashlib import file_digest, sha256
import json
import math
import os
from pathlib import Path, PurePosixPath
import plistlib
import re
import stat
import struct
import subprocess
import sys
import tempfile
import time

import poster_cache
from userspace import default_host, executable_uuids, spawn_diagnostics


TARGETS = {
    "com.apple.SpringBoard": "/System/Library/CoreServices/SpringBoard.app/SpringBoard",
    "com.apple.backboardd": "/usr/libexec/backboardd",
}
SERVICES = {
    **TARGETS,
    "com.apple.wirelessperceptiond": "/usr/libexec/wirelessperceptiond",
    "com.apple.configd": "/usr/libexec/configd",
    "com.apple.notifyd": "/usr/sbin/notifyd",
    "com.apple.runningboardd": "/usr/libexec/runningboardd",
    "com.apple.logd": "/usr/libexec/logd",
    "com.apple.logd_helper": "/usr/libexec/logd_helper",
    "com.apple.cfprefsd.xpc.daemon": "/usr/sbin/cfprefsd",
    "com.apple.cfprefsd.xpc.daemon.system": "/usr/sbin/cfprefsd",
    "com.apple.mobile.usermanagerd": "/usr/libexec/usermanagerd",
    "com.apple.lsd": "/usr/libexec/lsd",
    "com.apple.pluginkit.pkd": "/usr/libexec/pkd",
    "com.apple.purplebuddy.budd": "/System/Library/PrivateFrameworks/SetupAssistant.framework/budd",
    "com.apple.followupd": "/System/Library/PrivateFrameworks/CoreFollowUp.framework/followupd",
    "com.apple.iconservices.iconservicesagent": "/System/Library/CoreServices/iconservicesagent",
    "com.apple.analyticsd": "/System/Library/PrivateFrameworks/CoreAnalytics.framework/Support/analyticsd",
    "com.apple.systemstatusd": "/System/Library/PrivateFrameworks/SystemStatusServer.framework/Support/systemstatusd",
    "com.apple.mobile.installd": "/usr/libexec/installd",
    "com.apple.dmd": "/usr/libexec/dmd",
    "com.apple.managedconfiguration.profiled": "/usr/libexec/profiled",
    "com.apple.sleepd": "/System/Library/PrivateFrameworks/SleepDaemon.framework/sleepd",
    "com.apple.mobileactivationd": "/usr/libexec/mobileactivationd",
    "com.apple.mobile.keybagd": "/usr/libexec/keybagd",
    "com.apple.applekeystored": "/usr/libexec/applekeystored",
    "com.apple.distnoted.xpc.daemon": "/usr/sbin/distnoted",
    "com.apple.securityd": "/usr/libexec/securityd",
    "com.apple.timed": "/usr/libexec/timed",
    "com.apple.trustd": "/usr/libexec/trustd",
    "com.apple.containermanagerd": "/usr/libexec/containermanagerd",
    "com.apple.containermanagerd.system": "/usr/libexec/containermanagerd_system",
}
PROXY = "/usr/libexec/xpcproxy"
SPAWN = re.compile(r"^pc=[0-9a-f]+ posix_spawn\[244\] .*?\bpath=(\S+) .*? pid=(\d+) host-pid=\d+ suspended=[01] -> 0$")
SERVICE = re.compile(r"com\.apple\.xpc\.launchd\|.*?\((?:user/\d+|system)/([\w.-]+)(?: \[(\d+)\])?\) "
                     r"<(\w+)>: (.*)")
IMAGE = re.compile(r"system-image pid=(\d+) parent=(\d+) uid=(\d+) gid=(\d+) version=(\d+) platform=([01]) path=(/.+)")
DYLD = re.compile(r"^pc=[0-9a-f]+ proc_info\[336\] f ([0-9a-f]+) .* dyld-images-registered -> 0$")
APP_IDS = {"InputUI": "com.apple.InputUI", "Preferences": "com.apple.Preferences",
           "Setup": "com.apple.purplebuddy", "Spotlight": "com.apple.Spotlight"}
APP_PATHS = {f"/Applications/{name}.app/{name}": bundle for name, bundle in APP_IDS.items()}
UIKIT_JOB = (
    r"pc=[0-9a-f]{1,16} write\[4\] 3 [0-9a-f]{1,16} [0-9a-f]{1,8}com\.apple\.xpc\.launchd\|"
    r"[0-9]{4}-[0-9]{2}-[0-9]{2} [0-9]{2}:[0-9]{2}:[0-9]{2}\.[0-9]{6} "
    r"\(user/501/UIKitApplication:([A-Za-z0-9.-]+)\[[0-9a-f]{4}\]\[rb-legacy\]")
UIKIT_JOB_SUCCESS = re.compile(UIKIT_JOB + r" \[([1-9][0-9]{0,9})\]\) <Notice>: service spawned with pid \2")
UIKIT_JOB_FAILURE = re.compile(
    UIKIT_JOB + r"\) <Error>: Service could not initialize: "
    r"posix_spawn\((/Applications/\w+\.app/\w+)\) failed, error 0x([1-9a-f][0-9a-f]{0,3}) - [^|>\r\n]+")
UIKIT_SPAWN = re.compile(
    r"pc=[0-9a-f]{1,16} posix_spawn\[244\](?: [0-9a-f]{1,16}){5} path=(/Applications/\w+\.app/\w+) "
    r"([A-Za-z0-9/ ._=\[\]-]+) (?:-> errno ([1-9a-f][0-9a-f]{0,3})|"
    r"pid=([1-9][0-9]{0,9}) host-pid=[1-9][0-9]{0,9} suspended=0 -> 0)")
APP_OPEN = re.compile(r"pc=[0-9a-f]{1,16} open\[5\] [0-9a-f]{1,16} (?:0|4|100) 0 "
                      rf"path=/Applications/({'|'.join(APP_IDS)})\.app/(Info\.plist|\1) -> [0-9a-f]{{1,8}}")
# Count cold scan progress independently of the small app acceptance set.
LS_BUNDLE_ROOTS = {
    "Applications": ".app",
    "System/Library/CoreServices": ".app",
    "System/Library/Frameworks": ".framework",
    "System/Library/PrivateFrameworks": ".framework",
    "System/Library/ExtensionKit/Extensions": ".appex",
}
LS_INFO_OPEN = re.compile(
    r"pc=[0-9a-f]{1,16} (?:open\[5\]|open_nocancel\[398\]) [0-9a-f]{1,16} [0-9a-f]{1,8} 0 "
    rf"path=/({'|'.join(map(re.escape, LS_BUNDLE_ROOTS))})/([^/\r\n]{{1,255}})/Info\.plist -> [0-9a-f]{{1,8}}")
LS_TRIM = re.compile(r"boot-idle-trim resident-mib=\d+ available-mib=\d+")
# 24C69 lsd commits each store by renaming a sibling file in its own container.
LS_RENAME = re.compile(
    r"pc=[0-9a-f]{1,16} rename\[128\] [0-9a-f]{1,16} [0-9a-f]{1,16} path=/private/"
    r"(?P<store>var/mobile/Containers/Data/InternalDaemon/[A-F0-9]{8}(?:-[A-F0-9]{4}){3}-[A-F0-9]{12}/"
    r"Library/Caches/(?P<system>SystemDataOnly-)?com\.apple\.LaunchServices-35651616-v2)"
    r"\([0-9a-f]{1,8}~\)\.csstore path=/private/(?P=store)\.csstore -> 0")


MSG2 = re.compile(r"pc=[0-9a-f]{1,16} mach_msg2_trap\[-47\]((?: [0-9a-f]{1,16}){8})(.*?)"
                  r" -> (0|waiting thread=[1-9][0-9]*)")
ITERATOR = re.compile(r" io-iterator=[1-9a-f][0-9a-f]{0,7} wake=[1-9a-f][0-9a-f]{0,7} service=[0-9a-f]{1,8}"
                      r" mig=2884 ndr=[0-9]+ arg0=[0-9]+ arg1=[0-9]+ kr=0")
DISPLAY_RECV = re.compile(r" ipc=recv port=[1-9a-f][0-9a-f]{0,7} id=5b91d9 size=60 kr=0 sender=[1-9a-f][0-9a-f]{0,7} "
                          r" audit-pid=([1-9][0-9]{0,9}) audit-uid=[0-9]+ audit-gid=[0-9]+ audit-version=([1-9][0-9]{0,9})"
                          r" resumed thread=[1-9][0-9]* -> 0")
STOP = re.compile(r"stop pc=([0-9a-f]{1,16}) lr=[0-9a-f]{1,16} thread=[1-9][0-9]* sp=[0-9a-f]{1,16} fp=[0-9a-f]{1,16}")
FRAME = re.compile(r"frame\[([0-9]+)\]=([1-9a-f][0-9a-f]{0,11})")
WINDOW_QUEUE = re.compile(r"window-(?:hid|power) queue-(wake|drained) port=((?!ffffffff$)[1-9a-f][0-9a-f]{0,7})")
WINDOW_CONTACT = re.compile(r"window-hid contact phase=([1-4]) interval-ms=([0-9]{1,15}) lag-ms=([0-9]{1,15})")
WINDOW_SCANOUT = re.compile(r"window-scanout pid=(\d{1,10}) version=(\d{1,10}) token=(\d{1,10}) "
                            r"surface=(\d{1,10}) sequence=(\d{1,10}) tick=(\d{1,20})")
WINDOW_DEVICE = re.compile(r"window-(?:hid|power) pid=([1-9][0-9]{0,9}) version=([1-9][0-9]{0,9}) "
                           r"device=([1-9a-f][0-9a-f]{0,5}03) enabled=1")
WINDOW_OPEN = re.compile(r" io-connection=([1-9a-f][0-9a-f]{0,5}03) wake=0 service=([0-9a-f]{3,8}) "
                         r"mig=2862 ndr=3 arg0=0 arg1=1245184 kr=0")


# 24C69 QuartzCore. Right names are local to each worker. Check each packed
# header against its own send trace, and the client reply against its wait.
CA_PORT = r"[1-9a-f][0-9a-f]{0,5}03"
CA_TRAP = r"pc=[0-9a-f]{1,16} mach_msg2_trap\[-47\] [1-9a-f][0-9a-f]{0,15} "
CA_REQUEST = re.compile(CA_TRAP + r"(?:(?P<vector>500000003 280131513)|400000003 6c80131513) "
                        rf"(?P<reply>{CA_PORT})(?P<packed>[0-9a-f]{{6}}03) 9d0a[0-9a-f]{{6}}03 "
                        r"(?P=reply)00000005 (?(vector)2 0 vector=108\+40/152\+128|98 0)"
                        r"(?P<error> ipc=unsupported-descriptor kind=kernel disposition=19)?"
                        rf" ipc=send port=(?P<port>{CA_PORT}) id=9d0a size=108 kr=(?:1000000a -> 1000000a|0 -> "
                        r"(?P<wait>0|waiting thread=[1-9][0-9]{0,9}))")
CA_REPLY = re.compile(CA_TRAP + rf"400000001 7880000012 (?P<port>{CA_PORT}) 9d6e00000000 2 0 0 "
                      r"ipc=send port=(?P=port) id=9d6e size=120 kr=0 -> 0")
CA_RX = rf" ipc=recv port=(?P<rx>{CA_PORT}) id="
CA_AUDIT = (r" kr=0 sender=[1-9][0-9]{0,9}  audit-pid=(?P<pid>[1-9][0-9]{0,9}) audit-uid=501 audit-gid=501"
            r" audit-version=(?P<version>[1-9][0-9]{0,9}) ")
# The host may append an unrelated syscall to the dequeue trace. Its
# return code says nothing about the thread waiting for the reply.
CA_TAIL = (r"(?:resumed thread=(?P<resumed>[1-9][0-9]{0,9}) -> 0|"
           r"pc=[0-9a-f]{1,16} [a-z0-9_]{1,64}\[-?[0-9]{1,4}\][^\r\n]{0,1024})")
# The private task-name descriptor expands the request by four bytes.
CA_IN = re.compile(CA_RX + "9d0a size=112" + CA_AUDIT +
                   r"(?P<aux> ipc=aux size=40 )? ipc=ool size=(?(aux)(?:75|87)|(?:75|87|124)) "
                   r"(?:worker=[1-9][0-9]{0,9} flags=[0-9a-f]{1,8} events=1|" + CA_TAIL + ")")
# Two observed 24C69 deliveries of the auxiliary request. The second
# dequeue must be a different port and message with the exact same peer.
CA_WORKER = r"worker=[1-9][0-9]{0,9} flags=6e4004 events=1"
CA_AUX_IN = (CA_RX + "9d0a size=112(?P<peer>" + CA_AUDIT + ")" +
             r"(?P<aux> ipc=aux size=40 ) ipc=ool size=87 ")
CA_VECTOR_IN = re.compile(CA_TRAP + rf"50300080e 200000000 0 0 {CA_PORT}00000000 2 0 "
                          r"vector=0\+0/16384\+128" + CA_AUX_IN + " -> 0")
CA_JOINED_IN = re.compile(CA_AUX_IN + rf" ipc=recv port=(?!(?P=rx) ){CA_PORT} "
                          r"id=10000000 size=320(?P=peer) ipc=aux size=40 " + CA_WORKER)
# A worker notification still requires a later successful resume of the waiting thread.
CA_RETURN = re.compile(CA_RX + "9d6e size=120" + CA_AUDIT + "(?:" + CA_TAIL + "|" + CA_WORKER + ")")
CA_OTHER_WAIT = re.compile(CA_TRAP + rf"507000806 200000000 (?P<other>{CA_PORT})00000000 0 (?P=other)00000000 2 ffffffff "
                           r"vector=0\+0/3072\+128 -> waiting thread=([1-9][0-9]{0,9})")


# 24C69 IOHID queue. The shared entry expands one port descriptor by four
# bytes on the private wire. The reply right is local to each task.
HID_REQUEST = re.compile(CA_TRAP + rf"400304003 3480131513 (?P<reply>{CA_PORT})([0-9a-f]{{6}}03) "
                         rf"1117f00000603 (?P=reply)00000001 30 0 ipc=send port=({CA_PORT}) "
                         r"id=1117f size=52 kr=0 -> waiting thread=([1-9][0-9]{0,9})")
# The scheduler may dequeue a bootstrap reply or a display reply on another
# port before resuming this thread. Require that exact record and a distinct port.
HID_BOOTSTRAP = (rf"(?: ipc=recv port=(?!\1 ){CA_PORT} (?:"
                 r"id=20000000 size=116 kr=0 sender=[1-9][0-9]{0,9}  "
                 r"audit-pid=1 audit-uid=0 audit-gid=0 audit-version=1 |"
                 r"id=5b91df size=36 kr=0 sender=(?P=sender)  "
                 r"audit-pid=(?P=pid) audit-uid=501 audit-gid=501 audit-version=(?P=version) ))?")
HID_RETURN = re.compile(CA_RX + r"111e3 size=44 kr=0 sender=(?P<sender>[1-9][0-9]{0,9})  "
                        r"audit-pid=(?P<pid>[1-9][0-9]{0,9}) audit-uid=501 audit-gid=501 "
                        r"audit-version=(?P<version>[1-9][0-9]{0,9})  ipc=entry size=(?P<size>32768|147456) "
                        + HID_BOOTSTRAP + CA_TAIL)
HID_CONTROL = re.compile(CA_TRAP + rf"400000001 1800130013 (?P<port>{CA_PORT}) (?P<msg>1118[01])00000603 "
                         r"0 0 0 ipc=send port=(?P=port) id=(?P=msg) size=24 kr=0 -> 0")
HID_IN = re.compile(CA_RX + r"(1117f size=52|1118[01] size=24) kr=0 sender=([1-9][0-9]{0,9})  "
                    r"audit-pid=([1-9][0-9]{0,9}) audit-uid=501 audit-gid=501 audit-version=([1-9][0-9]{0,9}) "
                    r"worker=[1-9][0-9]{0,9} flags=[0-9a-f]{1,8} events=1")
HID_ENTRY = re.compile(CA_TRAP + rf"200000003 4480001513 (?P<reply>{CA_PORT})00000103 12d100000000 "
                       r"(?P=reply)00000001 40 0 memory-entry=0\+(?P<size>8000|24000) permission=60003 "
                       r"mig=4817 ndr=0 arg0=0 arg1=1245184 kr=0 -> 0")
HID_REPLY = re.compile(CA_TRAP + rf"400000001 2880000012 (?P<port>{CA_PORT}) 111e300000000 "
                       r"1 0 0 ipc=send port=(?P=port) id=111e3 size=40 kr=0 -> 0")


PANEL = re.compile(r"system-panel pid=([1-9][0-9]{0,9}) version=([1-9][0-9]{0,9}) "
                   r"token=([1-9][0-9]{0,9}) surface=([1-9][0-9]{0,9}) "
                   r"size=([1-9][0-9]{0,4})x([1-9][0-9]{0,4}) sequence=([1-9][0-9]{0,9})")
BMP = struct.Struct("<2sIHHIIiiHHIIiiII")


def panel_dimensions(display):
    # BootPanel stores the three command-line arguments as floats and
    # rounds positive double-precision products to the nearest pixel.
    width, _, tail = display.partition("x")
    height, sep, scale = tail.partition("@")
    w, h, s = struct.unpack("<fff", struct.pack("<fff", float(width), float(height), float(scale) if sep else 1))
    if not all(math.isfinite(v) and v > 0 for v in (w, h, s)):
        raise ValueError("Invalid display geometry")
    return math.floor(w * s + 0.5), math.floor(h * s + 0.5)


def panel_bitmap(path, width, height):
    """Verify the exact single-layer, top-down BGRA layout emitted by saveFrame."""
    if not path.is_file() or path.is_symlink():
        raise ValueError("Missing regular panel.bmp")
    size = width * height * 4
    header = BMP.pack(b"BM", BMP.size + size, 0, 0, BMP.size, 40, width, -height, 1, 32, 0, size, 0, 0, 0, 0)
    with path.open("rb") as source:
        if source.read(BMP.size) != header:
            raise ValueError("Invalid panel.bmp header")
        digest = sha256(header)
        first = None
        varied = False
        while size:
            length = min(size, 256 * 1024)
            data = source.read(length)
            if len(data) != length:
                raise ValueError("Truncated panel.bmp pixels")
            digest.update(data)
            size -= length
            # The reserved alpha byte alone cannot establish visible content.
            if first is None:
                first = data[:3]
            if not varied:
                varied = any(data[i::4].count(first[i]) != length // 4 for i in range(3))
        if source.read(1):
            raise ValueError("Trailing panel.bmp data")
    return digest.hexdigest(), varied


def inspect_panel(folder, display, panels, attempts, *, window=False):
    """Correlate a single capture or the first nonuniform desktop paint."""
    result = {"verified": False}
    if not window:
        result["path"] = "panel.bmp"
    event = "system-paint" if window else "system-panel"
    try:
        if not panels:
            raise ValueError(f"No {event} record")
        if len(panels) != 1 or not panels[0][1]:
            raise ValueError(f"Ambiguous or malformed {event} record")
        number, match = panels[0]
        pid, version, token, surface, w, h, sequence = map(int, match.groups())
        if (pid <= 1 or version <= 1 or max(pid, version, token, surface, sequence) > 0xffffffff or
                max(w, h) > 16384 or w * h > (16 << 20) or (w, h) != panel_dimensions(display)):
            raise ValueError("Invalid panel stamp or display size")
        candidates = [a for a in attempts if a["pid"] == pid and a["imageVerified"]]
        if len(candidates) != 1:
            raise ValueError("No unique verified backboardd worker")
        attempt = candidates[0]
        image = attempt["images"][int(attempt["viaProxy"])]
        if (image["version"] != version or number <= max(attempt["spawnLine"], attempt["launchdLine"]) or
                not attempt.get("scanoutLine") or (window and (image["uid"], image["gid"]) != (501, 501))):
            raise ValueError("Missing unique scanout for this backboardd image")
        result.update(pid=pid, version=version, token=token, surface=surface, width=w, height=h,
                      sequence=sequence, startupLine=number, worker=attempt["worker"], workerLine=attempt["scanoutLine"])
        if window:
            # The desktop logs only its first completed paint with varied RGB.
            # No screenshot or interaction is implied by this observation.
            result["verified"] = True
            return result
        digest, varied = panel_bitmap(folder / "panel.bmp", w, h)
        result.update(sha256=digest, nonUniformRGB=varied, verified=varied)
        if not varied:
            result["error"] = "Uniform RGB panel"
    except (OSError, ValueError, OverflowError) as error:
        result["error"] = str(error)
    return result


ICON_DIR = "var/mobile/Library/SpringBoard"
ICON_TMP = (rf"(?P<tmp>{re.escape(f'/{ICON_DIR}/(A Document Being Saved By SpringBoard)')}|"
            r"/var/mobile/tmp/NSIRD_SpringBoard_[A-Za-z0-9]{6})")
ICON_PC = r"pc=[0-9a-f]{1,16} "
ICON_PTR = r"[0-9a-f]{1,16}"
ICON_FD = r"[1-9a-f][0-9a-f]{0,7}"
ICON_OPEN = re.compile(ICON_PC + rf"open\[5\] {ICON_PTR} 40100000 0 path=/{ICON_DIR}/? -> ({ICON_FD})")
# A reused data volume can load its active layout without saving it again.
ICON_LOAD = re.compile(
    ICON_PC + rf"open\[5\] {ICON_PTR} 4 0 path=/{ICON_DIR}/IconState\.plist -> (?P<fd>{ICON_FD})\n" +
    ICON_PC + rf"fstat64\[339\] (?P=fd) {ICON_PTR} -> 0\n" +
    ICON_PC + rf"read\[3\] (?P=fd) {ICON_PTR} (?P<size>[1-9a-f][0-9a-f]{{0,7}}) -> (?P=size)\n" +
    ICON_PC + r"close\[6\] (?P=fd) -> 0")
# 24C69 writes a temporary file (in a sibling or NSIRD_SpringBoard_* dir) and commits it with renameat.
# Require the same directory descriptors, matching temp dir path, a complete write and a synced file.
ICON_SAVE = re.compile(
    ICON_PC + rf"mkdir\[136\] {ICON_PTR} 1c0 path={ICON_TMP} -> 0\n" +
    ICON_PC + rf"open\[5\] {ICON_PTR} 40100000 0 path=(?P=tmp)/ -> (?P<src>{ICON_FD})\n" +
    ICON_PC + rf"openat_dprotected_np\[218\] (?P=src) {ICON_PTR} a02 4 0 1b6 ffffffff "
              rf"path=(?P<file>(?:Desired)?IconState\.plist) -> (?P<fd>{ICON_FD})\n" +
    ICON_PC + rf"write\[4\] (?P=fd) {ICON_PTR} (?P<size>[1-9a-f][0-9a-f]{{0,7}}) -> (?P=size)\n" +
    ICON_PC + r"fsync\[95\] (?P=fd) -> 0\n" +
    ICON_PC + rf"renameat\[465\] (?P=src) {ICON_PTR} (?P<dst>{ICON_FD}) {ICON_PTR} "
              r"path=(?P=file) path=(?P=file) -> 0")


class IconStateTrace:
    def __init__(self):
        self.directory = None
        self.steps = []
        self.saves = {}
        self.loading = []
        self.loaded = None

    def observe(self, number, line):
        if f" path=/{ICON_DIR}/IconState.plist -> " in line and " open[5] " in line:
            self.loading = [(number, line)]
        elif self.loading:
            if number != self.loading[-1][0] + 1 or len(line) > 512:
                self.loading.clear()
            else:
                self.loading.append((number, line))
                if len(self.loading) == 4:
                    if match := ICON_LOAD.fullmatch("\n".join(step for _, step in self.loading)):
                        self.loaded = {"openLine": number - 3, "readLine": number - 1,
                                       "closeLine": number, "bytes": int(match["size"], 16)}
                    self.loading.clear()
        if match := ICON_OPEN.fullmatch(line):
            self.directory = number, match[1]
            self.steps.clear()
        elif self.directory:
            start, fd = self.directory
            if (number - start > 64 or len(line) > 512 or f" close[6] {fd} " in line or
                    " dup2[" in line or (" open" in line and line.endswith(f" -> {fd}"))):
                self.directory = None
                return
            if " mkdir[136] " in line:
                self.mkdir = number
                self.steps.clear()
            elif not self.steps or number != self.mkdir + len(self.steps):
                return
            self.steps.append(line)
            if len(self.steps) == 6:
                match = ICON_SAVE.fullmatch("\n".join(self.steps))
                self.steps.clear()
                if match and match["dst"] == fd and len({fd, match["src"], match["fd"]}) == 3:
                    row = self.saves.setdefault(match["file"], {"first": {
                        "directoryLine": start, "mkdirLine": number - 5, "tempDirectoryLine": number - 4,
                        "openLine": number - 3, "writeLine": number - 2, "fsyncLine": number - 1,
                        "renameLine": number}})
                    row["last"] = {"renameLine": number, "bytes": int(match["size"], 16)}


def read_observed_file(folder, relative, limit, expected_size=None):
    """Read one allowlisted guest path below the evidence folder, without following links."""
    path = folder
    try:
        parts = relative.split("/")
        if any(part in ("", ".", "..") or "\\" in part or ":" in part for part in parts):
            return
        for index, part in enumerate(("", *parts)):
            path /= part
            info = path.lstat()
            if getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
                return
            if index < len(parts) and not stat.S_ISDIR(info.st_mode):
                return
        size = info.st_size
        if (not stat.S_ISREG(info.st_mode) or info.st_nlink != 1 or not 0 < size <= limit or
                (expected_size is not None and size != expected_size)):
            return
        with path.open("rb") as stream:
            if not os.path.samestat(info, os.fstat(stream.fileno())):
                return
            data = stream.read(size + 1)
        if len(data) == size:
            return data
    except OSError:
        return


def application_cache_markers(data_dir, store):
    """Report only paired 24C69 CSStore strings, never a registration or launch claim."""
    # 24C69 stores after extension registration can reach 7,030,212 bytes. Only
    # accept larger stores if both declared ends match the file exactly.
    data = read_observed_file(data_dir, store.removeprefix("var/") + ".csstore", 8 << 20)
    if not data or len(data) < 20 or not data.startswith(b"bdsl\x02\x00"):
        return
    end, mirror = struct.unpack_from("<II", data, 12)
    if end != mirror or not 20 <= end <= len(data) or (len(data) > 1 << 20 and end != len(data)):
        return

    def contains(value):
        # Match the aligned, length-prefixed string, excluding plist fragments
        # and any trailing capacity beyond the observed end of the store.
        token = struct.pack("<I", len(value)) + value.encode("ascii") + bytes(-len(value) % 4)
        offset = data.find(token, 20, end)
        return offset >= 0 and offset % 4 == 0

    return [app for app, identifier in APP_IDS.items()
            if contains(f"/Applications/{app}.app/") and contains(identifier)]


def preferences_location(data_dir, name, size):
    """Read only the final, bounded binary plist. Its contents can differ from the first save."""
    if name not in ("DesiredIconState.plist", "IconState.plist") or not 40 <= size <= 1 << 20:
        return
    try:
        data = read_observed_file(data_dir, f"{ICON_DIR.removeprefix('var/')}/{name}", 1 << 20, size)
        if not data or not data.startswith(b"bplist00"):
            return
        offset, ref, count, root, table = struct.unpack_from(">6xBBQQQ", data, -32)
        if (offset not in (1, 2, 4, 8) or ref not in (1, 2, 4, 8) or not root < count <= 16384 or
                table < 8 or table + count * offset != size - 32):
            return
        state = plistlib.loads(data, fmt=plistlib.FMT_BINARY)
        pages = state.get("iconLists") if isinstance(state, dict) else None
        if not isinstance(pages, list) or len(pages) > 64:
            return
        found = None
        for page, items in enumerate(pages):
            if not isinstance(items, list) or len(items) > 1024:
                return
            for index, item in enumerate(items):
                if not isinstance(item, (str, dict)):
                    return
                if item == "com.apple.Preferences":
                    if found:
                        return
                    found = {"pageIndex0": page, "iconIndex0": index}
        return found
    except (OSError, ValueError, TypeError, OverflowError, RecursionError, plistlib.InvalidFileException):
        return


class ContextTrace:
    """Keep send results independent of any cross-worker correlation."""
    def __init__(self, client):
        self.client = client
        self.rows = []
        self.pending = None
        self.pairs = []
        self.ambiguous = False
        self.reply_ports = set()

    def observe(self, number, line, waits):
        if line.count(" id=9d0a") + line.count(" id=9d6e") > 1:
            self.ambiguous = True
            self.pending = None
            return
        if " id=9d0a " in line:
            if self.pending or len(self.pairs) >= 64 or len(self.rows) >= 64:
                self.ambiguous = True
            self.pending = None
            if len(self.rows) >= 64 or (self.ambiguous and not self.client):
                return
            if self.client:
                call = CA_REQUEST.fullmatch(line)
                if (not call or call["packed"].lstrip("0") != call["port"] or
                        call["reply"] == call["port"] or (call["error"] and call["wait"])):
                    return
                row = {"sendLine" if call["wait"] else "invalidRightLine": number}
                if call["vector"]:
                    row["auxBytes"] = 40
                self.rows.append(row)
                if call["wait"] and call["wait"].startswith("waiting"):
                    self.pending = (row, call["reply"], call["wait"].split("=")[1])
                    self.delivery = None
                    self.other = None
            elif request := (CA_IN.fullmatch(line) or CA_VECTOR_IN.fullmatch(line) or CA_JOINED_IN.fullmatch(line)):
                self.pending = (number, request)
            else:
                self.ambiguous = True
        elif " id=9d6e " in line and not self.pending:
            self.ambiguous = True
        elif self.pending and self.client:
            row, port, thread = self.pending
            reply = None
            if " id=9d6e " in line or line.startswith(f" ipc=recv port={port} "):
                reply = CA_RETURN.fullmatch(line)
                if not reply or self.delivery or reply[1] != port:
                    self.pending = None
                    return
                if reply[4] not in (None, thread):
                    # The scheduler can resume a different receive-only waiter.
                    # Require it to repeat exactly that wait before our thread resumes.
                    prior = waits.get(reply[4])
                    other = prior and CA_OTHER_WAIT.fullmatch(prior["text"])
                    if (not other or other[1] == port or other[2] != reply[4] or
                            prior["line"] >= row["sendLine"] or "auxBytes" not in row):
                        self.pending = None
                        return
                    self.other = (reply[4], prior["text"])
                self.delivery = ((int(reply[2]), int(reply[3])), number)
            if f"resumed thread={thread} " in line:
                self.pending = None
                if self.other and waits.get(self.other[0], {}).get("text") != self.other[1]:
                    return
                if self.delivery and (line == f"resumed thread={thread} -> 0" or
                                      (reply and reply[4] == thread)):
                    peer, received = self.delivery
                    self.pairs.append((peer, row, (received, number)))
        elif self.pending and " id=9d6e " in line:
            received, request = self.pending
            self.pending = None
            reply = CA_REPLY.fullmatch(line)
            if not reply or reply[1] == request["rx"] or reply[1] in self.reply_ports:
                self.ambiguous = True
                return
            self.reply_ports.add(reply[1])
            peer = int(request["pid"]), int(request["version"])
            self.pairs.append((peer, received, (number, bool(request["aux"]))))


def correlate_contexts(traces):
    # No cross-process transaction ID is logged. Only join complete,
    # non-overlapping exchanges in order within each verified image pair.
    pairs = {}
    for identity, trace in traces.items():
        if trace is None or trace.ambiguous or trace.pending:
            continue
        if trace.client and sum("sendLine" in row for row in trace.rows) != len(trace.pairs):
            continue
        for peer, first, last in trace.pairs:
            key = (identity, peer) if trace.client else (peer, identity)
            sends, replies = pairs.setdefault(key, ([], []))
            (sends if trace.client else replies).append((first, last))
    for (client, server), (sends, replies) in pairs.items():
        if client[0] == server[0] or len(sends) != len(replies):
            continue
        if any(("auxBytes" in row) != aux for (row, _), (_, (_, aux)) in zip(sends, replies)):
            continue
        for (row, (reply, resumed)), (received, (sent, _)) in zip(sends, replies):
            row.update(receive9d6eLine=reply, resumeLine=resumed, backboardd={
                "pid": server[0], "version": server[1], "receive9d0aLine": received, "send9d6eLine": sent})


class HidQueueClient:
    """Track sequential 32 and 144 KiB exchanges on distinct control ports."""
    def __init__(self, milestones):
        self.milestones, self.exchanges = milestones, {}
        self.request = self.reply = self.peer = None
        self.ambiguous = False

    def observe(self, number, line):
        if self.ambiguous:
            return
        if " id=1117f " in line:
            call = HID_REQUEST.fullmatch(line)
            if (self.request or not call or call[2].lstrip("0") != call[3] or call[1] == call[3] or
                    any(port == call[3] for port, *_ in self.exchanges.values())):
                self.ambiguous = True
                return
            self.request = call
            self.lines = {"send1117fLine": number}
        elif " id=1118" in line and (ctrl := HID_CONTROL.fullmatch(line)):
            for port, _, _, controls in self.exchanges.values():
                if ctrl[1] == port and len(controls) < 2:
                    controls.append((ctrl[2], number))
        elif self.request:
            port, thread = self.request[1], self.request[4]
            reply = None
            if " id=111e3 " in line or line.startswith(f" ipc=recv port={port} "):
                reply = HID_RETURN.fullmatch(line)
                if (self.reply or not reply or reply["rx"] != port or reply["resumed"] not in (None, thread) or
                        line.count(" id=111e3 ") != 1 or int(reply["size"]) in self.exchanges):
                    self.ambiguous = True
                    return
                peer = int(reply["pid"]), int(reply["version"])
                if self.peer not in (None, peer) or any(
                        sender != reply["sender"] for _, sender, _, _ in self.exchanges.values()):
                    self.ambiguous = True
                    return
                self.peer, self.reply = peer, reply
                self.lines["receive111e3Line"] = number
            if f"resumed thread={thread} " in line:
                if not self.reply or not (line == f"resumed thread={thread} -> 0" or
                                          (reply and reply["resumed"] == thread)):
                    self.ambiguous = True
                    return
                self.lines["resumeLine"] = number
                self.exchanges[int(self.reply["size"])] = (self.request[3], self.reply["sender"], self.lines, [])
                self.request = self.reply = None
        elif " id=111e3 " in line:
            self.ambiguous = True


class HidQueueServer:
    """One backboardd can serve multiple SpringBoard launches."""
    def __init__(self):
        self.exchanges = {}
        self.pending = self.overlap = False
        self.request = None
        self.lines = {}

    def observe(self, number, line):
        if self.overlap:
            return
        if " id=1117f " in line:
            # Include other clients in overlap detection. The reply trace has
            # no audit fields, so an overlapping request cannot be paired.
            if self.pending:
                self.overlap = True
                return
            self.pending = True
            self.request = HID_IN.fullmatch(line)
            self.size = None
            self.lines = {"receive1117fLine": number}
        elif self.pending and self.request and " memory-entry=" in line:
            entry = HID_ENTRY.fullmatch(line)
            if "makeEntry4817Line" in self.lines or not entry:
                self.lines["invalid"] = True
            else:
                self.size = int(entry["size"], 16)
            self.lines["makeEntry4817Line"] = number
        elif " id=111e3 " in line:
            if not self.pending:
                self.overlap = True
                return
            self.pending = False
            if not self.request:
                return
            peer = int(self.request[4]), int(self.request[5])
            reply = HID_REPLY.fullmatch(line)
            if peer not in self.exchanges and len(self.exchanges) >= 64:
                self.overlap = True
                return
            entries = self.exchanges.setdefault(peer, {})
            if (entries is None or not reply or reply[1] == self.request[1] or not self.size or
                    "invalid" in self.lines or self.size in entries or
                    any(port == self.request[1] or sender != self.request[3] for port, sender, _, _ in entries.values())):
                self.exchanges[peer] = None
                return
            self.lines["send111e3Line"] = number
            entries[self.size] = (self.request[1], self.request[3], self.lines, [])
        elif " id=11180 " in line or " id=11181 " in line:
            if ctrl := HID_IN.fullmatch(line):
                entries = self.exchanges.get((int(ctrl[4]), int(ctrl[5])))
                for port, sender, _, controls in (entries or {}).values():
                    if (port, sender) == (ctrl[1], ctrl[3]) and len(controls) < 2:
                        controls.append((ctrl[2].split()[0], number))


def correlate_queues(queues):
    # Control messages prove neither activity nor input delivery.
    for identity, client in queues.items():
        if not isinstance(client, HidQueueClient) or client.ambiguous or client.request or not client.exchanges:
            continue
        server = queues.get(client.peer)
        if (not isinstance(server, HidQueueServer) or server.overlap or server.pending or
                not server.exchanges.get(identity) or identity[0] == client.peer[0]):
            continue
        # Each call is synchronous. The size sequence must agree on both
        # sides before we can pair their task-local control ports.
        entries = server.exchanges[identity]
        if list(entries) != list(client.exchanges):
            continue
        for size, (_, _, lines, sent_controls) in client.exchanges.items():
            _, _, server_lines, received_controls = entries[size]
            back = dict(server_lines, pid=client.peer[0], version=client.peer[1])
            row = dict(lines, entryBytes=size, backboardd=back)
            for msg, sent, received in zip(("11180", "11181"), sent_controls, received_controls):
                if msg != sent[0] or msg != received[0]:
                    break
                row[f"send{msg}Line"] = sent[1]
                back[f"receive{msg}Line"] = received[1]
            client.milestones["ioHidQueue" if size == 32768 else "ioHidQueue144KiB"] = row


class WindowInputTrace:
    """Keep the desktop shortcut and worker queue observations independent."""
    def __init__(self, paint, shortcuts):
        self.pid, self.version, _, _, self.width, self.height, self.sequence = map(int, paint.groups())
        self.shortcuts = shortcuts
        self.submissions = dict.fromkeys(seq for _, seq in shortcuts)
        self.latest = 0
        self.pending = None
        self.after = []
        self.wake = None

    def observe(self, number, line):
        if " withdraw=" in line or " panel-power=" in line or " mig=2867 " in line:
            self.pending = None
            self.wake = None
        if self.latest is None or not line.startswith("system-scanout "):
            return
        pending, self.pending = self.pending, None
        marker = PANEL.fullmatch("system-panel " + line[len("system-scanout "):])
        if not marker:
            self.latest = None
            return
        pid, version, token, surface, width, height, sequence = map(int, marker.groups())
        if ((pid, version, width, height) != (self.pid, self.version, self.width, self.height) or
                max(token, surface, sequence) > 0xffffffff or sequence <= self.latest):
            # A reset, duplicate or switch makes the frame sequence ambiguous.
            self.latest = None
            return
        self.latest = sequence
        if sequence in self.submissions:
            self.submissions[sequence] = number
        if pending and sequence > self.sequence:
            self.after.append((pending, {"line": number, "sequence": sequence}))

    def queue(self, power, previous, current):
        self.pending = None
        if not power and previous and previous is self.wake and "drainedLine" in previous[1]:
            self.pending = previous[1]
        self.wake = None if power else current

    def report(self, result):
        paint = result["windowPaint"]
        if not paint["verified"] or self.latest is None:
            return
        for number, sequence in self.shortcuts:
            worker_line = self.submissions[sequence]
            if (number > paint["startupLine"] and worker_line and worker_line >= paint["workerLine"]):
                result.setdefault("windowSwipes", []).append(
                    {"startupLine": number, "sequence": sequence, "workerLine": worker_line})
        for wake, frame in self.after:
            if wake["line"] > paint["workerLine"]:
                wake["firstScanoutAfterDrain"] = frame


class WindowHidSetup:
    """Report the longest ordered prefix from one connection, never event delivery."""
    def __init__(self, device, number, *, button=False):
        self.device = device
        self.button = button
        self.lines = {"deviceLine": number}
        self.connections = {}

    def observe(self, number, msg_id, remote, shape, detail):
        if "queueRegistered2867Line" in self.lines:
            return
        if msg_id == 2884 and shape == (204, 0x80001513, 1) and ITERATOR.fullmatch(detail):
            if not self.button and f" service={self.device} mig=2884 ndr=3 arg0=0 arg1=1310720 " in detail:
                self.lines.setdefault("match2884Line", number)
            return
        # The iterator trace only reports the first device (digitizer).
        # For the second, require the exact service on the open RPC.
        if (msg_id == 2862 and shape == (80, 0x80001513, 2) and (self.button or "match2884Line" in self.lines) and
                (opened := WINDOW_OPEN.fullmatch(detail)) and opened[2] == f"{remote:x}" == self.device and
                opened[1] != self.device and len(self.connections) < 16):
            row = {"deviceLine": self.lines["deviceLine"], "open2862Line": number}
            if not self.button:
                row["match2884Line"] = self.lines["match2884Line"]
            self.connections[int(opened[1], 16)] = row
        elif row := self.connections.get(remote):
            if (msg_id == 2863 and shape == (72, 0x80001513, 1) and
                    detail == " mig=2863 ndr=3 arg0=0 arg1=1245184 kr=0"):
                row.setdefault("map2863Line", number)
            elif msg_id == 2867 and shape == (60, 0x80001513, 1):
                # The trace prints request[28] as ndr. It is the low byte of
                # the port descriptor here: 03 for local names, 00 to clear.
                if detail == " mig=2867 ndr=3 arg0=0 arg1=1310720 kr=0" and "map2863Line" in row:
                    row["queueRegistered2867Line"] = number
                elif detail == " mig=2867 ndr=0 arg0=0 arg1=1310720 kr=0":
                    del self.connections[remote]
            elif msg_id in (2816, 2864) or (msg_id == 2865 and detail == " mig=2865 ndr=1 arg0=1 arg1=1 kr=0"):
                del self.connections[remote]
        else:
            return
        if len(row) > len(self.lines):
            self.lines = row.copy()


class BacklightReads:
    """The three successful property reads used to initialize the 24C69 panel."""
    steps = ((92, "IODisplayParameters", 1, "parametersLine"),
             (116, "backlight-calibration-parameters", 10, "calibrationLine"),
             (108, "backlight-marketing-table", 10, "curveLine"))

    def __init__(self):
        self.service = None
        self.lines = {}

    def observe(self, number, remote, size, detail):
        if len(self.lines) == len(self.steps) or (self.service and self.service != remote):
            return
        expected, key, plane_bytes, field = self.steps[len(self.lines)]
        if size == expected and detail == (f" backlight-rpc=2889 property={key}"
                                          f" mig=2889 ndr=1 arg0=0 arg1={plane_bytes} kr=0"):
            self.service = remote
            self.lines[field] = number


def record_milestone(events, number, line, *, window_hid=False, setup=None, button=None, backlight=None):
    """Only retain line numbers, trap outcomes and guest code addresses."""
    if stop := events.get("stop"):
        frames = stop["frames"]
        if (len(frames) < 32 and number == stop["line"] + len(frames) + 1 and
                (frame := FRAME.fullmatch(line)) and frame[1] == str(len(frames)) and
                int(frame[2], 16) < (1 << 47)):
            frames.append({"line": number, "pc": "0x" + frame[2]})
        return
    if stop := STOP.fullmatch(line):
        events["stop"] = {"line": number, "pc": "0x" + stop[1], "frames": []}
        return
    if received := DISPLAY_RECV.fullmatch(line):
        samples = events.setdefault("displayReceive5b91d9", [])
        if len(samples) < 16:
            samples.append({"line": number, "senderPid": int(received[1]), "senderVersion": int(received[2])})
        return
    if not (trap := MSG2.fullmatch(line)):
        return

    # mach_msg2 packs the message ID into the high half of x4. Match the
    # actual send layout, never a coincidental substring of a port or PC.
    _, flags, header, ports, message, counts, _, _ = (int(x, 16) for x in trap[1].split())
    remote, msg_id = ports & 0xffffffff, message >> 32
    size, bits, descriptors = header >> 32, header & 0xffffffff, counts & 0xffffffff
    detail, outcome = trap[2], trap[3]
    if not remote or not (flags & 1):
        return
    if (outcome == "0" and flags & 2 and ports >> 32 == counts >> 32 != 0 and not (message & 0xffffffff)):
        if window_hid and setup:
            setup.observe(number, msg_id, remote, (size, bits, descriptors), detail)
        if window_hid and button:
            button.observe(number, msg_id, remote, (size, bits, descriptors), detail)
            if (msg_id == 2865 and (size, bits, descriptors) == (92, 0x1513, 0) and
                    remote != ports >> 32 and remote != 0xffffffff and
                    (power := re.fullmatch(r" panel-method=12 in=0 out=0/0 panel-power=([01]) "
                                          r"mig=2865 ndr=1 arg0=12 arg1=1 kr=0", detail))):
                rows = events.setdefault("panelPower", [])
                if len(rows) < 16:
                    rows.append({"line": number, "powered": power[1] == "1"})
        if (backlight and msg_id == 2889 and bits == 0x1513 and not descriptors and
                remote != 0xffffffff and remote != ports >> 32):
            backlight.observe(number, remote, size, detail)
    if (msg_id == 2884 and size >= 56 and bits == 0x80001513 and descriptors == 1 and
            outcome == "0" and ITERATOR.fullmatch(detail)):
        event = "ioIterator2884"
    elif msg_id == 70000 and (size, bits, descriptors) == (104, 0x80131513, 4) and not detail:
        event = "hidRequest70000"
    elif msg_id == 70100 and (size, bits, descriptors) == (40, 0x80000012, 1) and not detail and outcome == "0":
        event = "hidReply70100"
    elif (msg_id == 0x5b9175 and size == 24 and not descriptors and
          detail == f" ipc=send port={remote:x} id=5b9175 size=24 kr=0"):
        event = "displaySend5b9175"
    elif (msg_id == 0x5b91d9 and (size, bits, descriptors) == (60, 0x12, 0) and outcome == "0" and
          detail == f" ipc=send port={remote:x} id=5b91d9 size=60 kr=0"):
        event = "displayReply5b91d9"
    else:
        return
    # A send followed by a wait is distinct from a completed trap. Neither
    # implies a paired reply, a displayed frame, or delivered input.
    samples = events.setdefault(event, [])
    if len(samples) < 16:
        samples.append({"line": number, "trap": "0" if outcome == "0" else "waiting"})


def seed_service_data(root, data):
    # Keep the immutable restore image distinct from the new writable volume.
    # Never import a previous boot's account store or reuse a host link.
    relative = Path("db/DarwinDirectory/local/recordStore.data")
    source = root / "private/var" / relative
    if not source.is_file():
        return []
    if not source.resolve().is_relative_to(root.resolve()) or source.stat().st_nlink != 1:
        raise ValueError("Invalid DarwinDirectory seed path")
    version = root / "System/Library/CoreServices/SystemVersion.plist"
    if not version.is_file() or plistlib.loads(version.read_bytes()).get("ProductBuildVersion") != "24C69":
        return []
    if source.stat().st_size != 43016:
        raise ValueError("Unexpected DarwinDirectory seed size")
    contents = source.read_bytes()
    if sha256(contents).hexdigest() != "d8a45ba07476ba9c60ee6eb81cd43365c78ac4ce5df738b901ce05645886629f":
        raise ValueError("Unexpected D27AP 24C69 DarwinDirectory seed")
    directories = ["db/DarwinDirectory/local/users", "db/DarwinDirectory/local/groups",
                   "db/lockdown", "db/lsd", "db/biome", "db/analyticsd", "db/coreml",
                   "mobile/Library/Application Support", "mobile/Library/Preferences",
                   "mobile/Library/Logs", "mobile/Media"]
    for directory in directories:
        (data / directory).mkdir(parents=True, exist_ok=True)
    with (data / relative).open("xb") as out:
        out.write(contents)
    return directories


def prepare_initial_directories(root, data, *, logs, users):
    """On a fresh volume these parents must exist before the first daemons race to use them."""
    log_dirs = ["db/diagnostics", "db/uuidtext", "log/com.apple.xpc.launchd", "logs"] if logs else []
    user_dirs = []
    if users:
        user_dirs = ["root/Library/Preferences", "mobile/Library/MobileContainerManager",
                     "mobile/Library/Caches", "boot", "keybags", "run", "tmp"]
        if (root / "usr/share/zoneinfo.default/+VERSION").is_file():
            user_dirs.extend(("db/timezone/tz", "mobile/tmp"))
    for directory in log_dirs + user_dirs:
        (data / directory).mkdir(parents=True)
    if users:
        user_dirs.extend(seed_service_data(root, data))
    return log_dirs, user_dirs


def daemon_definitions(sysroot):
    with (sysroot / "System/Library/xpc/launchd.plist").open("rb") as source:
        config = plistlib.load(source)
    if not isinstance(config, dict) or not isinstance(config.get("LaunchDaemons"), dict):
        raise ValueError("Missing LaunchDaemons dictionary in launchd.plist")
    return config["LaunchDaemons"]


def daemon_inventory(sysroot, *, definitions=None, labels=None):
    """Group unambiguous firmware labels by executable availability."""
    if definitions is None:
        definitions = daemon_definitions(sysroot)
    # Some firmware versions contain several entries for the same Label.
    # A label-wide override is safe only when all entries agree on a path.
    programs = {}
    for job in definitions.values():
        if not isinstance(job, dict):
            continue
        label, args = job.get("Label"), job.get("ProgramArguments")
        program = job.get("Program", args[0] if isinstance(args, list) and args else None)
        if not isinstance(label, str) or not label:
            continue
        if not isinstance(program, str) or programs.setdefault(label, program) != program:
            programs[label] = None
    installed, missing = {}, {}
    for label, program in programs.items():
        if not program or (labels is not None and label not in labels):
            continue
        path = PurePosixPath(program)
        if path.root != "/" or ".." in path.parts or any(c in program for c in "\\:\0"):
            continue
        candidate = sysroot.joinpath(*path.parts[1:])
        if not candidate.resolve().is_relative_to(sysroot):
            continue
        if candidate.is_file():
            installed[label] = program
        elif not candidate.exists():
            missing[label] = program
    return installed, missing


def disable_missing_jobs(sysroot, data):
    """Only seed the new /var. Leave launchd's signed job database untouched."""
    _, missing = daemon_inventory(sysroot)
    output = data / "db/com.apple.xpc.launchd/disabled.plist"
    output.parent.mkdir(parents=True)
    with output.open("xb") as stream:
        plistlib.dump(dict.fromkeys(missing, True), stream, fmt=plistlib.FMT_BINARY)
    return dict(sorted(missing.items()))


def configure_services(root, data, profile, reuse, *, sync_overrides=False, definitions=None):
    """The daily launcher may reconcile an existing, marked iDroid volume."""
    marker = data / "iUWP/ios-service-profile"
    if reuse and os.path.lexists(marker) != (profile == "idroid"):
        raise ValueError("service profile does not match the data volume")
    if profile == "full":
        return {}
    import idroid_services
    labels = idroid_services.DISABLED
    installed, missing = daemon_inventory(root, definitions=definitions, labels=labels)
    inventory = installed | missing
    jobs = {label: inventory[label] for label in sorted(labels & inventory.keys())}
    if not jobs:
        raise ValueError("no matching iDroid jobs in the supplied LaunchDaemons inventory")
    relative = "db/com.apple.xpc.launchd/disabled.plist"
    override = idroid_services.volume_path(data, relative)
    if reuse:
        if (not marker.resolve().is_relative_to(data) or not marker.is_file() or
                marker.stat().st_size > 32 or marker.read_bytes().strip() != b"idroid"):
            raise ValueError("invalid iDroid service profile marker")
        if sync_overrides:
            migrated = idroid_services.volume_path(data, "db/com.apple.xpc.launchd/disabled.migrated")
            if os.path.lexists(migrated) and not migrated.is_file():
                raise ValueError("invalid iDroid migration marker")
            idroid_services.merge_preferences(data, relative, dict.fromkeys(labels, True),
                                               remove=idroid_services.RULES["reenable"], fmt=plistlib.FMT_XML)
            if not os.path.lexists(migrated):
                migrated.touch(exist_ok=False)
        else:
            if not override.is_file() or override.stat().st_size > 4 << 20:
                raise ValueError("missing or invalid iDroid service overrides")
            current = plistlib.loads(override.read_bytes())
            if not isinstance(current, dict) or any(current.get(label) is not True for label in jobs):
                raise ValueError("incomplete iDroid service overrides on reused volume")
    else:
        marker.parent.mkdir(exist_ok=True)
        with marker.open("x", encoding="ascii") as stream:
            stream.write("idroid\n")
        override.parent.mkdir(parents=True, exist_ok=True)
        with override.open("xb") as stream:
            plistlib.dump(idroid_services.disabled_database({}), stream, fmt=plistlib.FMT_XML)
        override.with_name("disabled.migrated").touch(exist_ok=False)
    return jobs


# 24C69 requests a task name via XPC. The private descriptor adds four
# bytes on the wire. Match local port names only within their own process.
RBS = SERVICES["com.apple.runningboardd"]
BOARD = TARGETS["com.apple.SpringBoard"]
BACK = TARGETS["com.apple.backboardd"]
TASK_BOOT = re.compile(rf"ipc=boot-adopt port={CA_PORT} task=([1-9][0-9]{{0,9}})")
TASK_AUDIT = (r" kr=0 sender=(?P<task>[1-9][0-9]{0,9})  audit-pid=(?P<pid>[1-9][0-9]{0,9}) "
              r"audit-uid=%d audit-gid=%d audit-version=(?P<version>[1-9][0-9]{0,9}) ")
TASK_REQUEST = re.compile(CA_TRAP + rf"500100231 200131513 (?P<rx>{CA_PORT})(?P<packed>[0-9a-f]{{8}}) "
                          rf"4000000000000603 0 56ff0000000000 0 vector=192\+40/0\+0 ipc=send port=(?P<port>{CA_PORT}) "
                          r"id=40000000 size=192 kr=0 -> 0")
TASK_IN = re.compile(CA_RX + "40000000 size=192" + TASK_AUDIT % (501, 501) +
                     r" ipc=aux size=40 worker=[1-9][0-9]* flags=6e4002 events=1")
TASK_TARGET = r" pid=(?P<app>[1-9][0-9]{0,9}) version=(?P<generation>[1-9][0-9]{0,9})"
TASK_COPY = re.compile(CA_TRAP + rf"500040001 280000012 (?P<port>{CA_PORT}) 2000000000000000 1 0 0 "
                       r"vector=332\+0/0\+0 ipc=broker-task-copy" + TASK_TARGET +
                       r" ipc=send port=(?P=port) id=20000000 size=332 kr=0 -> 0")
TASK_REPLY = re.compile(CA_RX + "20000000 size=336" + TASK_AUDIT % (0, 0) +
                        " ipc=broker-task-received" + TASK_TARGET + r" live=(?P<live>[01])" + CA_TAIL)
TASK_DIRECT = re.compile(CA_RX + "77494e74 size=104" + TASK_AUDIT % (501, 501) +
                         r"worker=[1-9][0-9]* flags=6e4006 events=1")


# 24C69 one-way QuartzCore messages. The packed byte count and complex
# bit must agree with the send trace and descriptor count.
APP_SEND = re.compile(CA_TRAP + r"400000001 (?P<bytes>[1-9a-f][0-9a-f]{1,3})(?:(?P<complex>8)|0)0130013 "
                      rf"(?P<rx>{CA_PORT}) (?P<id>9c42|9d0b)00000603 (?(complex)1|0) 0 0 "
                      r"ipc=send port=(?P=rx) id=(?P=id) size=(?P<size>[1-9][0-9]{1,4}) kr=0 -> 0")
# Only the two observed parked layouts: 72 bytes inline, or 92 with one descriptor.
APP_WAIT = re.compile(CA_TRAP + r"400000001 (?:(?P<complex>5c8)|480)0130013 "
                      rf"(?P<port>{CA_PORT}) 9c4200000603 (?(complex)1|0) 0 0 "
                      r"ipc=send-wait port=(?P=port) id=9c42 size=(?P<size>(?(complex)92|72)) "
                      r"-> waiting thread=(?P<thread>[1-9][0-9]{0,9})")
APP_RETRY = re.compile(rf" ipc=send port=(?P<port>{CA_PORT}) id=9c42 size=(?P<size>72|92) kr=0(?:"
                       r"resumed thread=(?P<thread>[1-9][0-9]{0,9}) -> 0|"
                       r"pc=[0-9a-f]{1,16} workq_kernreturn\[368\] 100 [1-9a-f][0-9a-f]{0,15} 2 0 "
                       rf"change\(id={CA_PORT} filter=-8 flags=196 fflags=700020e qos=800020ff err=0\) "
                       r"change\(id=[1-9a-f][0-9a-f]{0,15} filter=-17 flags=7 fflags=1 qos=0 err=0\) -> 0|"
                       r"pc=[0-9a-f]{1,16} gettid\[286\] [1-9a-f][0-9a-f]{0,15} [1-9a-f][0-9a-f]{0,15} -> errno 3)")
APP_RECEIVE = re.compile(rf"(?P<vector>{CA_TRAP}50300080e 200000000 0 0 {CA_PORT}00000000 2 0 "
                         r"vector=0\+0/16384\+128)?" + CA_RX + r"(?P<id>9c42|9d0b) size=(?P<size>[1-9][0-9]{1,4})" +
                         TASK_AUDIT % (501, 501) + "(?(vector) -> 0|" + CA_TAIL + ")")
APP_QUEUED = re.compile(CA_RX + r"9c42 size=(?P<size>[1-9][0-9]{1,4})" + TASK_AUDIT % (501, 501) +
                        r"(?:worker=[1-9][0-9]* flags=(?:3e0000|6e400[456]) events=1|"
                        r"resumed thread=(?P<thread>[1-9][0-9]{0,9}) -> (?P<grant>[1-9a-f][0-9a-f]{0,5}03))")
# The current owner is a thread ID, independent of the waiting thread and ticket.
APP_MUTEX = re.compile(r"pc=[0-9a-f]{1,16} psynch_mutexwait\[301\] [1-9a-f][0-9a-f]{0,15} "
                       r"([1-9a-f][0-9a-f]{0,5}00)([0-9a-f]{6}02) \1 [1-9a-f][0-9a-f]{0,7} 20a0 "
                       r"-> waiting thread=([1-9][0-9]{0,9})")
APP_ULOCK_RX = re.compile(CA_RX + r"9c42 size=(?P<size>92)" + TASK_AUDIT % (501, 501) +
                          r"resumed thread=(?P<thread>[1-9][0-9]{0,9}) -> 1")
APP_ULOCK_WAIT = re.compile(r"pc=[0-9a-f]{1,16} ulock_wait2\[544\] 1050002 [1-9a-f][0-9a-f]{0,15} "
                            r"[1-9a-f][0-9a-f]{0,5}02 0 0 -> waiting thread=([1-9][0-9]{0,9})")
# A second dequeue may share a line only on a different port with the same full audit.
APP_JOINED = re.compile(CA_RX + r"9c42 size=(?P<size>7584|10512)(?P<peer>" + TASK_AUDIT % (501, 501) +
                        rf") ipc=recv port=(?!(?P=rx) ){CA_PORT} id=10000000 size=1136(?P=peer)" + CA_WORKER)

# 24C69 synchronizes via a one-shot descriptor, then a separate timed receive.
SYNC_CLIENT = (
    re.compile(CA_TRAP + rf"400000001 4480130013 (?P<port>{CA_PORT}) 9d0900000603 1 0 0 "
               r"ipc=send port=(?P=port) id=9d09 size=68 kr=0 -> 0"),
    re.compile(CA_TRAP + rf"400000102 0 0 0 (?P<port>{CA_PORT})00000000 68 3e8 "
               r"-> waiting thread=(?P<thread>[1-9][0-9]{0,9})"),
    re.compile(CA_RX + "73796e63 size=36" + TASK_AUDIT % (501, 501) +
               r"resumed thread=(?P<thread>[1-9][0-9]{0,9}) -> 0"),
)
SYNC_SERVER = (
    re.compile(rf"(?P<vector>{CA_TRAP}50300080e 200000000 0 0 (?P<set>{CA_PORT})00000000 2 0 "
               r"vector=0\+0/16384\+128)?" + CA_RX + "9d09 size=68" + TASK_AUDIT % (501, 501) +
               "(?(vector) -> 0|" + CA_TAIL + ")"),
    re.compile(CA_TRAP + rf"400000001 2400000012 (?P<port>{CA_PORT}) 73796e6300000000 0 0 0 "
               r"ipc=send port=(?P=port) id=73796e63 size=36 kr=0 -> 0"),
)


class AppTransactions:
    """One local port per side per context generation. Never infer presentation from a delivery."""
    limit = 128

    def __init__(self, peer=None):
        self.peer, self.port, self.last = peer, None, None
        self.commits = []
        self.wait = self.queued = None
        self.retired_ports = set()
        self.resumed_commits = []
        self.resumed_port = None
        self.resumed_last = None

    def observe_send(self, number, line):
        if self.commits is None:
            return
        sending = "ipc=send" in line and (" id=9c42 " in line or " id=9d0b " in line)
        if self.wait:
            # A parked send commits only at a successful retry. Its thread
            # may resume separately, after unrelated work on another thread.
            thread, size = self.wait
            if not sending and not re.search(rf"(?:waiting|resumed) thread={thread}\b", line):
                return
            retry = APP_RETRY.fullmatch(line)
            active_port = self.resumed_port if self.last else self.port
            if (retry and not self.queued and retry["port"] == active_port and
                    retry["size"] == size and retry["thread"] in (None, thread)):
                self.queued = number
                if not retry["thread"]:
                    return
            elif not self.queued or line != f"resumed thread={thread} -> 0":
                self.commits = None
                return
            (self.resumed_commits if self.last else self.commits).append((int(size), self.queued))
            self.wait = self.queued = None
        elif sending:
            wait = APP_WAIT.fullmatch(line)
            if (wait and self.port in (None, wait["port"]) and self.last is None and len(self.commits) < self.limit):
                self.port = wait["port"]
            elif (wait and self.last and self.resumed_last is None and wait["port"] not in self.retired_ports and
                  self.resumed_port in (None, wait["port"]) and self.resumed_commits is not None and
                  len(self.resumed_commits) < self.limit):
                self.resumed_port = wait["port"]
            else:
                self.observe(number, line)
                return
            self.wait = wait["thread"], wait["size"]

    def observe(self, number, line, waits=None):
        if self.commits is None:
            return
        if line.count(" ipc=") != 1 or line.count(" id=") != 1 or (self.peer and line.count(" audit-pid=") != 1):
            packet = self.peer and APP_JOINED.fullmatch(line)
            if not packet:
                self.commits = None
                return
        elif self.peer:
            packet = APP_RECEIVE.fullmatch(line) or APP_QUEUED.fullmatch(line) or APP_ULOCK_RX.fullmatch(line)
            if packet and packet.re is APP_QUEUED and not packet["thread"] and int(packet["size"]) not in (
                    60, 72, 80, 92, 1888) and not (72 <= int(packet["size"]) <= 16384 and int(packet["size"]) % 4 == 0):
                packet = None
            if packet and packet.re is not APP_RECEIVE and packet["thread"]:
                # pollShared can dequeue before an unrelated lock wait resumes.
                # The trailing value belongs to that wait, never the Mach result.
                prior = (waits or {}).get(packet["thread"], {}).get("text", "")
                if packet.re is APP_ULOCK_RX:
                    wait = APP_ULOCK_WAIT.fullmatch(prior)
                    if not wait or wait[1] != packet["thread"]:
                        packet = None
                else:
                    if int(packet["size"]) not in (72, 80, 1888):
                        packet = None
                    else:
                        wait = APP_MUTEX.fullmatch(prior)
                        if not wait or wait[3] != packet["thread"] or (int(wait[2], 16) | 3) != int(packet["grant"], 16):
                            packet = None
        else:
            packet = APP_SEND.fullmatch(line)
        size = int(packet["size"]) if packet else 0
        # After a clean 0x9d0b detach on the first context port, allow one reactivated
        # generation ONLY on a strictly distinct port (never on a retired port).
        if self.last:
            if not self.port or self.resumed_last is not None or not packet or packet["rx"] in self.retired_ports:
                if " id=9d0b " in line:
                    self.last = False
                else:
                    self.commits = None
                return
            valid = self.resumed_port in (None, packet["rx"])
            if valid:
                if self.peer:
                    valid = (packet["task"], packet["pid"], packet["version"]) == self.peer
                else:
                    valid = int(packet["bytes"], 16) == size and (size != 60 or not packet["complex"])
            if " id=9d0b " in line:
                self.resumed_last = number if valid and size == 24 and (self.peer or not packet["complex"]) else False
            elif valid and (size == 60 or 72 <= size <= 16384) and size % 4 == 0 and len(self.resumed_commits) < self.limit:
                self.resumed_port = packet["rx"]
                self.resumed_commits.append((size, number))
            else:
                self.resumed_commits = None
            return
        valid = packet and self.port in (None, packet["rx"]) and self.last is None
        if valid:
            if self.peer:
                valid = (packet["task"], packet["pid"], packet["version"]) == self.peer
            else:
                valid = int(packet["bytes"], 16) == size and (size != 60 or not packet["complex"])
        if " id=9d0b " in line:
            if valid and size == 24 and (self.peer or not packet["complex"]):
                self.last = number
                if self.port:
                    self.retired_ports.add(self.port)
                else:
                    self.retired_ports.add(packet["rx"])
            else:
                self.last = False
        elif valid and (size == 60 or 72 <= size <= 16384) and size % 4 == 0 and len(self.commits) < self.limit:
            self.port = packet["rx"]
            self.commits.append((size, number))
        else:
            self.commits = None


# 24C69 first-boot readiness, scene lifecycle, watchdog, and app-switching markers.
BOOT_SHUTDOWN_REASONS = frozenset((
    "window-close", "test-stop", "guest-exit", "budget-timeout", "instruction-budget",
    "no-frame", "guest-abort", "critical-child", "error",
))
BOOT_SHUTDOWN = re.compile(r"boot-shutdown reason=([a-z0-9-]+) exit=(-?[0-9]{1,10})")
LAUNCHD_NO_AKS = re.compile(r"com\.apple\.xpc\.launchd\|.*<Notice>: failed to find AppleKeyStore service$")
SB_AKS_LOOKUP = re.compile(CA_TRAP + r"200000003 5000001513 [1-9a-f][0-9a-f]{0,5}03[0-9a-f]{6}03 af900000000 "
                           r"[1-9a-f][0-9a-f]{0,5}0300000000 30 0 mig=2809 ndr=1 arg0=0 arg1=37 "
                           r"kr=(?P<kr>-?[0-9]+) -> 0")
SB_COVERSHEET = re.compile(ICON_PC + r"open\[5\] [0-9a-f]{1,16} (?:0|4|100) 0 "
                           r"path=/System/Library/PrivateFrameworks/CoverSheet\.framework/CoverSheet\.loctable -> " + ICON_FD)
SB_TOUCH_PROFILE = re.compile(ICON_PC + r"open\[5\] [0-9a-f]{1,16} (?:0|4|100) 0 "
                              r"path=/System/Library/EventTimingProfiles/D27\.Touch\.plist -> " + ICON_FD)
SB_PASSCODE_LA = re.compile(ICON_PC + r"open\[5\] [0-9a-f]{1,16} (?:0|4|100) 0 "
                            r"path=/System/Library/PrivateFrameworks/LocalAuthenticationPrivateUI\.framework/checkmark\.caml -> " + ICON_FD)
SB_PASSCODE_KEY = re.compile(ICON_PC + r"(?:open\[5\] [0-9a-f]{1,16} (?:0|4|100) 0|"
                             r"getattrlist\[220\] (?:[0-9a-f]{1,16} ){5}attrs=[0-9a-f/]+) "
                             r"path=/var/mobile/Library/Caches/TelephonyUI-10/en-[0-9]-[A-Z ]*--white\.png -> (?:[1-9a-f][0-9a-f]{0,7}|0|errno 2)")
SB_SNAPSHOT = re.compile(ICON_PC + r"(?P<op>mkdirat\[475\] [0-9a-f]{1,16} [0-9a-f]{1,16} [0-9a-f]{1,4}|"
                         r"open\[5\] [0-9a-f]{1,16} [0-9a-f]{1,8} [0-9a-f]{1,4}|"
                         r"unlink\[10\] [0-9a-f]{1,16}) "
                         r"path=/private/var/mobile/Containers/Data/Application/[A-F0-9-]{36}/Library/SplashBoard/Snapshots/"
                         r"sceneID:(?P<bundle>com\.apple\.(?:purplebuddy|Preferences))-default(?:/[^/\s]+)? -> (?P<res>0|[1-9a-f][0-9a-f]{0,7})")
SB_APP_IPC = re.compile(r" ipc=recv port=" + CA_PORT + r" id=[0-9a-f]{1,8} size=[1-9][0-9]{0,5}" +
                        TASK_AUDIT % (501, 501))
RBS_SUSPEND = re.compile(ICON_PC + r"(?P<op>pid_suspend\[433\]|pid_resume\[434\]) (?P<pid>[1-9a-f][0-9a-f]{0,7})"
                         r"(?: ipc=foreground-task pid=(?P<peer>[1-9][0-9]{0,9}) version=(?P<version>[1-9][0-9]{0,9}))?"
                         r" -> (?P<res>0|errno [1-9a-f][0-9a-f]{0,3})")
RBS_ROLE = re.compile(ICON_PC + r"setpriority\[96\] 6 (?P<pid>[1-9a-f][0-9a-f]{0,7}) (?P<role>[0-9a-f]{1,4}) -> (?P<res>0|errno [1-9a-f][0-9a-f]{0,3})")
RBS_WATCHDOG = re.compile(ICON_PC + r"terminate_with_payload\[520\] (?P<pid>[1-9a-f][0-9a-f]{0,7}) "
                          r"(?P<ns>[0-9a-f]{1,8}) (?P<code>[0-9a-f]{1,16}) (?:[0-9a-f]{1,16} ){4}-> (?P<res>0|errno [1-9a-f][0-9a-f]{0,3})")
WINDOW_POWER_PRESS = re.compile(r"window-power short-press sequence=([1-9][0-9]{0,9})")
FIRST_BOOT_KEY_SERVICES = (
    "com.apple.SpringBoard",
    "com.apple.backboardd",
    "com.apple.runningboardd",
    "com.apple.lsd",
    "com.apple.containermanagerd",
    "com.apple.containermanagerd.system",
    "com.apple.mobile.usermanagerd",
    "com.apple.mobile.keybagd",
    "com.apple.applekeystored",
    "com.apple.configd",
    "com.apple.distnoted.xpc.daemon",
    "com.apple.managedconfiguration.profiled",
    "com.apple.purplebuddy.budd",
)


def _record_rbs_result(res):
    return {"ok": res == "0", **({} if res == "0" else {"errno": int(res.split()[1], 16)})}


class ApplicationTrace:
    def __init__(self, program, traces):
        self.program, self.adopts, self.closed, self.invalid = program, [], False, False
        self.pending, self.replies, self.direct = None, {}, {}
        self.task_requests = {}
        self.sent = AppTransactions() if APP_PATHS.get(program) in (APP_IDS["Setup"], APP_IDS["Preferences"]) else None
        self.received = {}
        self.sync = {} if program == BACK else []
        self.pending_sync = None
        self.direct_all = {}
        self.rbs_lifecycle = {}
        self.watchdogs = {}
        self.snapshots = {}
        self.ui_state = {}
        self.scanout_records = []
        if program == BACK:
            # Verified application workers are collected before the services.
            self.received = {t.identity[1]: AppTransactions(t.identity) for t in traces.values() if t and t.sent}

    def observe_sync(self, number, line, waits):
        # A server reply carries no requester identity. A second request
        # before the reply makes the whole sequence ambiguous.
        packet = " id=9d09 " in line or " id=73796e63 " in line
        if self.sent:
            if self.sync is None:
                return
            step = len(self.sync) % len(SYNC_CLIENT)
            if step == 2:
                # Another thread may commit layers while the main thread is
                # parked. Require the same pending receive and no port reuse.
                start, blocked = self.sync[-1]
                port = blocked["port"]
                if (waits.get(blocked["thread"], {}).get("line") != start or
                        (not packet and (f"port={port} " in line or f" {port}00000000 " in line))):
                    self.sync = None
                    return
            if not packet and step != 1:
                return
            match = SYNC_CLIENT[step].fullmatch(line)
            if not match or len(self.sync) >= len(SYNC_CLIENT) * AppTransactions.limit:
                self.sync = None
            else:
                self.sync.append((number, match))
            return
        if self.sync is None or not packet:
            return
        if " id=9d09 " in line:
            if self.pending_sync is not None:
                self.sync = None
                return
            match = SYNC_SERVER[0].fullmatch(line)
            if not match:
                self.sync = None
                return
            pid = match["pid"]
            rows = self.sync.setdefault(pid, [])
            if rows is None or len(rows) >= len(SYNC_SERVER) * AppTransactions.limit:
                self.sync = None
                return
            self.pending_sync = (pid, (number, match))
        elif " id=73796e63 " in line:
            if self.pending_sync is None:
                self.sync = None
                return
            pid, req = self.pending_sync
            self.pending_sync = None
            match = SYNC_SERVER[1].fullmatch(line)
            if not match:
                self.sync = None
                return
            self.sync[pid].extend((req, (number, match)))

    def observe(self, number, line, active, waits):
        if line.startswith("ipc=boot-adopt"):
            self.adopts.append((number, TASK_BOOT.fullmatch(line)))
        if " exit[1] " in line or STOP.fullmatch(line) or line.startswith("system child:"):
            self.closed = True
            self.invalid |= not active
        if active and "dyld-images-registered" in line:
            self.invalid = True
        if not active or self.closed:
            return
        if self.program not in (RBS, BOARD):
            if self.sent or self.received:
                self.observe_sync(number, line, waits)
            if self.sent:
                self.sent.observe_send(number, line)
            elif self.received:
                if line.startswith("system-scanout "):
                    if self.scanout_records is not None:
                        marker = PANEL.fullmatch("system-panel " + line[len("system-scanout "):])
                        if not marker:
                            self.scanout_records = None
                        else:
                            spid, sver, token, surface, w, h, seq = map(int, marker.groups())
                            if (spid <= 1 or sver <= 1 or max(spid, sver, token, surface, seq) > 0xffffffff or
                                    max(w, h) > 16384 or w * h > (16 << 20)):
                                self.scanout_records = None
                            else:
                                self.scanout_records.append((number, spid, sver, seq))
                if "ipc=recv " in line and (" id=9c42 " in line or " id=9d0b " in line):
                    for pid in set(re.findall(r" audit-pid=([0-9]{1,10}) ", line)):
                        if pid in self.received:
                            self.received[pid].observe(number, line, waits)
            return
        if self.program == RBS:
            if m := RBS_WATCHDOG.fullmatch(line):
                target_pid = str(int(m["pid"], 16))
                rows = self.watchdogs.setdefault(target_pid, [])
                if len(rows) < 16:
                    rows.append({"line": number, "namespace": int(m["ns"], 16),
                                 "code": "0x" + m["code"].lower(), **_record_rbs_result(m["res"])})
            elif m := RBS_SUSPEND.fullmatch(line):
                target_pid = str(int(m["pid"], 16))
                kind = "suspend" if m["op"].startswith("pid_suspend") else "resume"
                rows = self.rbs_lifecycle.setdefault(target_pid, [])
                if len(rows) < 32 and m["peer"] in (None, target_pid):
                    rows.append({"line": number, "op": kind, **_record_rbs_result(m["res"])})
                    if m["version"] is not None:
                        rows[-1]["targetVersion"] = int(m["version"])
            elif m := RBS_ROLE.fullmatch(line):
                target_pid = str(int(m["pid"], 16))
                rows = self.rbs_lifecycle.setdefault(target_pid, [])
                if len(rows) < 32:
                    rows.append({"line": number, "op": "role", "role": int(m["role"], 16),
                                 **_record_rbs_result(m["res"])})
        if self.program == BOARD:
            if "mig=2809 " in line and "arg1=37 " in line and (m := SB_AKS_LOOKUP.fullmatch(line)):
                aks = self.ui_state.setdefault("appleKeyStoreLookups", {"ok": 0, "notFound": 0})
                if m["kr"] == "0":
                    aks["ok"] += 1
                    aks.setdefault("firstOkLine", number)
                else:
                    aks["notFound"] += 1
                    aks.setdefault("firstErrorLine", number)
            elif "CoverSheet.loctable" in line and SB_COVERSHEET.fullmatch(line):
                self.ui_state.setdefault("coverSheetLoctableLine", number)
            elif "D27.Touch.plist" in line and SB_TOUCH_PROFILE.fullmatch(line):
                self.ui_state.setdefault("touchProfileLine", number)
            elif "checkmark.caml" in line and SB_PASSCODE_LA.fullmatch(line):
                self.ui_state.setdefault("passcodeCheckmarkLine", number)
            elif "TelephonyUI-10/" in line and SB_PASSCODE_KEY.fullmatch(line):
                self.ui_state.setdefault("passcodeKeypadFirstLine", number)
                self.ui_state["passcodeKeypadHits"] = self.ui_state.get("passcodeKeypadHits", 0) + 1
            elif "SplashBoard/Snapshots/sceneID:" in line and (m := SB_SNAPSHOT.fullmatch(line)):
                snap = self.snapshots.setdefault(m["bundle"], {})
                if m["op"].startswith("mkdirat"):
                    snap.setdefault("dirLine", number)
                elif m["op"].startswith("open"):
                    snap.setdefault("createLine", number)
                elif m["op"].startswith("unlink"):
                    snap.setdefault("unlinkLine", number)
        if "ipc=broker-task-" in line:
            # Never replace an ambiguous first copy or receipt with a later retry.
            if target := re.search(r"ipc=broker-task-(?:copy|received) pid=([0-9]{1,10}) ", line):
                packet = TASK_COPY if self.program == RBS else TASK_REPLY
                reply = packet.fullmatch(line)
                request = self.pending
                if self.program == BOARD:
                    request = self.task_requests.pop(reply["rx"], None) if reply else None
                    if not reply:
                        self.task_requests.clear()
                self.replies.setdefault(target[1], (number, reply, request))
            self.pending = None
        elif self.program == RBS and " id=40000000 " in line:
            self.pending = TASK_IN.fullmatch(line)
        elif self.program == BOARD:
            # Other SpringBoard threads can send unrelated XPC calls while
            # the broker is copying a task name. Only the local reply right
            # links the two records. An overlapping reuse is ambiguous.
            if " id=40000000 " in line and (request := TASK_REQUEST.fullmatch(line)):
                rx = request["rx"]
                self.task_requests[rx] = None if rx in self.task_requests else request
            elif self.task_requests:
                if m := re.search(r"ipc=recv port=([0-9a-f]+) ", line):
                    self.task_requests.pop(m[1], None)
                if " id=40000000 " in line and "ipc=send " in line:
                    if m := re.match(CA_TRAP + rf"[0-9a-f]+ [0-9a-f]+ ({CA_PORT})[0-9a-f]{{8}} ", line):
                        self.task_requests.pop(m[1], None)
                    elif " size=192 " in line:
                        self.task_requests.clear()
        if self.program == BOARD and "ipc=recv " in line:
            for pid in re.findall(r" audit-pid=([0-9]{1,10}) ", line):
                self.direct.setdefault(pid, (number, TASK_DIRECT.fullmatch(line)))
            for m in SB_APP_IPC.finditer(line):
                key = (m["task"], m["pid"], m["version"])
                rec = self.direct_all.setdefault(key, {"firstLine": number, "lastLine": number, "count": 0})
                rec["lastLine"] = number
                rec["count"] += 1

    def register(self, traces, images, target):
        uid = 0 if self.program == RBS else 501
        if (self.invalid or len(self.adopts) != len(images) or target["uid"] != uid or target["gid"] != uid or
                any(not m or n >= image["line"] for (n, m), image in zip(self.adopts, images)) or
                (len(images) == 2 and self.adopts[1][0] <= images[0]["dyldLine"]) or
                len({m[1] for _, m in self.adopts}) != 1):
            return
        self.identity = self.adopts[-1][1][1], str(target["pid"]), str(target["version"])
        if self.program == BACK:
            validated = []
            prev_seq = 0
            if self.scanout_records is None:
                validated = None
            else:
                for line_no, spid, sver, seq in self.scanout_records:
                    if spid != target["pid"] or sver != target["version"] or seq <= prev_seq:
                        validated = None
                        break
                    prev_seq = seq
                    validated.append((line_no, seq))
            self.scanout_lines = validated
        key = target["pid"] if self.program in APP_PATHS else self.program
        traces[key] = self if key not in traces else None


def distinct_identities(*identities):
    return all(len(set(col)) == len(identities) and all(1 < int(x) <= 0xffffffff for x in col)
               for col in zip(*identities))


def correlate_sync(client, server, received):
    if server.sync is None or server.pending_sync is not None:
        return
    tx, rx = client.sync, server.sync.get(client.identity[1])
    if not tx or not rx or len(tx) % 3 or len(rx) != len(tx) // 3 * 2:
        return
    # Bind each generation to its own QuartzCore channel. A complete 9c42 history
    # is optional because a sync can succeed after an unrecognized commit.
    # If both sides detached via 0x9d0b, allow post-detach syncs ONLY on a new distinct port pair.
    both_detached = bool(client.sent.last and received.last)
    app_port = client.sent.port or tx[0][1]["port"]
    back_port = received.port or rx[0][1]["rx"]
    resumed_app_port = client.sent.resumed_port
    resumed_back_port = received.resumed_port
    app_replies, back_replies = set(), set()
    rows = []
    for i in range(len(tx) // 3):
        (send, request), (wait, blocked), (resume, reply) = tx[3 * i:3 * i + 3]
        (receive, incoming), (answer, response) = rx[2 * i:2 * i + 2]
        post_detach = bool(both_detached and send > client.sent.last and receive > received.last)
        if post_detach:
            if resumed_app_port is None:
                resumed_app_port = request["port"]
            if resumed_back_port is None:
                resumed_back_port = incoming["rx"]
            if (resumed_app_port == app_port or resumed_back_port == back_port or
                    (client.sent.resumed_last and resume >= client.sent.resumed_last) or
                    (received.resumed_last and answer >= received.resumed_last)):
                return
            cur_app_port, cur_back_port = resumed_app_port, resumed_back_port
            c_commits, r_commits = client.sent.resumed_commits, received.resumed_commits
        else:
            if ((client.sent.last and resume >= client.sent.last) or
                    (received.last and answer >= received.last)):
                return
            cur_app_port, cur_back_port = app_port, back_port
            c_commits, r_commits = client.sent.commits, received.commits
        if (request["port"] != cur_app_port or incoming["rx"] != cur_back_port or
                (incoming["task"], incoming["pid"], incoming["version"]) != client.identity or
                (reply["task"], reply["pid"], reply["version"]) != server.identity or
                wait != send + 1 or blocked["thread"] != reply["thread"] or
                blocked["port"] != reply["rx"] or reply["rx"] == cur_app_port or reply["rx"] in app_replies or
                incoming["set"] == cur_back_port or response["port"] in (incoming["set"], cur_back_port) or
                response["port"] in back_replies):
            return
        # On the same channel the request cannot overtake an earlier commit.
        if (c_commits is not None and r_commits is not None and
                [size for size, line in c_commits if line < send] !=
                [size for size, line in r_commits if line < receive]):
            return
        app_replies.add(reply["rx"])
        back_replies.add(response["port"])
        row = dict(send9d09Line=send, waitLine=wait, receive9d09Line=receive,
                   sendSyncLine=answer, receiveSyncLine=resume)
        if post_detach:
            row["postDetach"] = True
        rows.append(row)
    return rows


def correlate_transactions(applications, traces, ambiguous):
    server = traces.get(BACK)
    if not server or int(server.identity[1]) in ambiguous:
        return
    for app in applications.values():
        for attempt in app["attempts"]:
            client = traces.get(attempt.get("pid"))
            if not attempt.get("imageVerified") or not client or not client.sent:
                continue
            sent, received = client.sent, server.received.get(client.identity[1])
            if not received or not distinct_identities(client.identity, server.identity):
                continue
            back = {"pid": int(server.identity[1]), "version": int(server.identity[2])}
            if sync := correlate_sync(client, server, received):
                back["quartzCoreSync"] = sync
                attempt["backboardd"] = back
            if (sent.wait or not sent.commits or not received.commits or
                    [s for s, _ in sent.commits] != [s for s, _ in received.commits]):
                continue
            # Only join complete, ordered sequences. The two port namespaces are independent.
            rows = [{"bytes": size, "sendLine": tx, "receiveLine": rx}
                    for (size, tx), (_, rx) in zip(sent.commits, received.commits)]
            attempt["backboardd"] = back
            back["quartzCore9c42"] = rows
            if sent.last and received.last:
                back["quartzCore9d0b"] = {"sendLine": sent.last, "receiveLine": received.last}
                if (sent.resumed_commits and received.resumed_commits and
                        [s for s, _ in sent.resumed_commits] == [s for s, _ in received.resumed_commits]):
                    back["quartzCoreResumed9c42"] = [
                        {"bytes": size, "sendLine": tx, "receiveLine": rx}
                        for (size, tx), (_, rx) in zip(sent.resumed_commits, received.resumed_commits)
                    ]


def correlate_task_names(applications, traces, ambiguous):
    board, broker = traces.get(BOARD), traces.get(RBS)
    if not board or not broker or {int(board.identity[1]), int(broker.identity[1])} & ambiguous:
        return
    for app in applications.values():
        for attempt in app["attempts"]:
            target = traces.get(attempt.get("pid"))
            if not attempt.get("imageVerified") or not target:
                continue
            identities = board.identity, broker.identity, target.identity
            if not distinct_identities(*identities):
                continue
            _, pid, version = target.identity
            _, sent, incoming = broker.replies.get(pid, (None,) * 3)
            number, reply, request = board.replies.get(pid, (None,) * 3)
            first, direct = board.direct.get(pid, (None, None))
            if (all((sent, incoming, reply, request, direct)) and request["rx"] == reply["rx"] and
                    int(request["packed"], 16) == int(request["port"], 16) and
                    all((m["app"], m["generation"]) == (pid, version) for m in (sent, reply)) and
                    all((m["task"], m["pid"], m["version"]) == identity
                        for m, identity in zip((incoming, reply, direct), identities))):
                attempt["firstTaskNameReply"] = {"springBoardLine": number, "live": reply["live"] == "1",
                                                 "firstAppAuditLine": first}


def _attempt_crashed_or_watchdog(attempt):
    if attempt.get("stop") or attempt.get("watchdogViolations"):
        return True
    exit_rec = attempt.get("exit")
    if not exit_rec:
        return False
    status = re.fullmatch(r"pc=[0-9a-f]{1,16} exit\[1\] ([0-9a-f]{1,2}) -> 0", exit_rec["text"])
    return not status or int(status[1], 16) != 0


def _attempt_terminated_unexpectedly(attempt):
    return bool(attempt.get("exit") or attempt.get("stop") or attempt.get("watchdogViolations"))


def correlate_lifecycle(result, traces, ambiguous):
    """Correlate RunningBoard lifecycle/watchdog events, Setup scene transitions, and Settings round-trip."""
    board, broker, server = traces.get(BOARD), traces.get(RBS), traces.get(BACK)
    board_ok = bool(board and int(board.identity[1]) not in ambiguous)
    broker_ok = bool(broker and int(broker.identity[1]) not in ambiguous)
    server_ok = bool(server and int(server.identity[1]) not in ambiguous)

    # Attach RunningBoard lifecycle & watchdog evidence to verified application attempts.
    for bundle, app in result["applications"].items():
        for attempt in app["attempts"]:
            if not attempt.get("imageVerified"):
                continue
            pid_int = attempt.get("pid")
            target = traces.get(pid_int)
            if not target or pid_int in ambiguous:
                continue
            pid_str = target.identity[1]
            if broker_ok and distinct_identities(broker.identity, target.identity):
                if watchdogs := broker.watchdogs.get(pid_str):
                    attempt["watchdogViolations"] = watchdogs
                rbs_ops = [op for op in broker.rbs_lifecycle.get(pid_str, [])
                           if "targetVersion" not in op or str(op["targetVersion"]) == target.identity[2]]
                if rbs_ops:
                    attempt["runningBoardLifecycle"] = rbs_ops
            if board_ok and distinct_identities(board.identity, target.identity):
                if ipc := board.direct_all.get(target.identity):
                    attempt["springBoardDirectIpc"] = dict(ipc)
                if snap := board.snapshots.get(bundle):
                    attempt["splashBoardSnapshot"] = dict(snap)

    # First-boot readiness and screen-state summary (strictly factual, never claims homeScreen/interaction).
    services = result["services"]
    verified_key = [svc for svc in FIRST_BOOT_KEY_SERVICES if services.get(svc, {}).get("imageVerified")]
    missing_key = [svc for svc in FIRST_BOOT_KEY_SERVICES if not services.get(svc, {}).get("imageVerified")]
    keybag_direct = services["com.apple.mobile.keybagd"].get("directLaunches", [])
    keybag_init_exit = keybag_direct[0].get("exitCode") if len(keybag_direct) == 1 else None
    lsd_apps = {}
    for att in services["com.apple.lsd"]["attempts"]:
        if att.get("imageVerified") and att.get("applicationCacheMarkers"):
            for scope, info in att["applicationCacheMarkers"].items():
                lsd_apps[scope] = list(info["apps"])
    sb_ui = dict(board.ui_state) if board_ok else {}
    aks_missing_line = result.get("launchdAppleKeyStoreMissingLine")
    aks_sb = sb_ui.get("appleKeyStoreLookups", {})
    aks_ready = bool(result["launchdVerified"] and aks_missing_line is None and
                     keybag_init_exit == 0 and aks_sb.get("ok", 0) > 0 and aks_sb.get("notFound", 0) == 0)

    # Swipe-up & passcode gate vs Setup reactivation discrimination.
    swipes = result.get("windowSwipes", [])
    passcode_detected = bool(sb_ui.get("passcodeCheckmarkLine") or sb_ui.get("passcodeKeypadFirstLine"))
    bb_scanouts = (server.scanout_lines or []) if (server_ok and server.scanout_lines is not None) else []
    swipe_worker_lines = [s["workerLine"] for s in swipes]
    first_swipe_bb_line = swipe_worker_lines[0] if swipe_worker_lines else None
    touch_line = sb_ui.get("touchProfileLine")

    setup_attempts = [a for a in result["applications"].get("com.apple.purplebuddy", {}).get("attempts", [])
                      if a.get("imageVerified")]
    setup_lifecycle = {"launched": bool(setup_attempts), "watchdogDetected": False}
    if setup_attempts:
        first_setup = setup_attempts[0]
        bb_info = first_setup.get("backboardd", {})
        rbs_ops = first_setup.get("runningBoardLifecycle", [])
        suspends = [op for op in rbs_ops if op["op"] == "suspend"]
        resumes = [op for op in rbs_ops if op["op"] == "resume"]
        watchdogs = [w for a in setup_attempts for w in a.get("watchdogViolations", [])
                     if w["code"] == "0x8badf00d"]
        sync_rows = bb_info.get("quartzCoreSync", [])
        c9c42_rows = bb_info.get("quartzCore9c42", []) + bb_info.get("quartzCoreResumed9c42", [])
        c9d0b = bb_info.get("quartzCore9d0b")
        warmup_ok = bool(first_setup.get("firstTaskNameReply", {}).get("live") and sync_rows and not watchdogs)
        suspend_ok = any(op["ok"] for op in suspends)
        backgrounded = bool(c9d0b or suspend_ok or first_setup.get("splashBoardSnapshot"))
        post_swipe_reactivated = False
        if first_swipe_bb_line is not None and not passcode_detected and not _attempt_terminated_unexpectedly(first_setup):
            updates = [row["receive9d09Line"] for row in sync_rows] + [row["receiveLine"] for row in c9c42_rows]
            update = min((line for line in updates if line > first_swipe_bb_line), default=None)
            post_scanout = next((seq for line, seq in bb_scanouts if update and line > update), None)
            post_sb_ipc = (touch_line is not None and
                           first_setup.get("springBoardDirectIpc", {}).get("lastLine", 0) > touch_line)
            post_swipe_reactivated = bool(post_scanout and post_sb_ipc)
            if post_swipe_reactivated and not watchdogs:
                setup_lifecycle["responseSequence"] = post_scanout
        setup_lifecycle.update(
            pid=first_setup["pid"],
            version=first_setup["version"],
            warmupReady=warmup_ok,
            backgroundedUnderLock=backgrounded,
            detached9d0b=bool(c9d0b),
            suspendRequested=bool(suspends),
            suspendSucceeded=suspend_ok,
            resumeRequested=bool(resumes),
            resumeSucceeded=any(op["ok"] for op in resumes),
            watchdogDetected=bool(watchdogs),
            terminatedUnexpectedly=_attempt_terminated_unexpectedly(first_setup),
            postSwipeReactivated=post_swipe_reactivated,
        )
    elif result["applications"].get("com.apple.purplebuddy", {}).get("attempts"):
        setup_lifecycle["watchdogDetected"] = False

    # Screen-state classification (observed evidence only).
    paint_ok = bool(result.get("windowPaint", {}).get("verified") or result.get("panelOutput", {}).get("verified"))
    prefs_attempts = [a for a in result["applications"].get("com.apple.Preferences", {}).get("attempts", [])
                      if a.get("imageVerified")]
    if not paint_ok:
        screen_state = "no-frame"
    elif passcode_detected:
        screen_state = "passcode-gate"
    elif setup_lifecycle.get("postSwipeReactivated"):
        screen_state = "setup-onboarding"
    elif prefs_attempts:
        screen_state = "app-active-or-home"
    elif sb_ui.get("coverSheetLoctableLine"):
        screen_state = "welcome-coversheet"
    else:
        screen_state = "unknown"

    result["firstBootReadiness"] = {
        "launchdVerified": result["launchdVerified"],
        "targetImagesVerified": result["targetImagesVerified"],
        "keyServicesVerified": verified_key,
        "keyServicesMissing": missing_key,
        "allKeyServicesVerified": not missing_key,
        "appleKeyStoreReady": aks_ready,
        "keybagDirectInitExitCode": keybag_init_exit,
        "launchdAppleKeyStoreMissingLine": aks_missing_line,
        "lsdIndexedApps": lsd_apps,
        "screenState": screen_state,
        "passcodeGateDetected": passcode_detected,
        "springBoardUiEvidence": sb_ui,
        "setupLifecycle": setup_lifecycle,
    }

    # Settings (com.apple.Preferences) app-switching round-trip evaluation.
    prefs_app = result["applications"].get("com.apple.Preferences", {})
    prefs_all = prefs_app.get("attempts", [])
    settings_rt = {
        "preconditions": {
            "lsdIndexed": any("Preferences" in apps for apps in lsd_apps.values()),
            "iconStateLocated": bool(result.get("preferencesInFinalIconState")),
        },
        "launched": False,
        "firstFrameSynced": False,
        "returnedToHome": False,
        "reactivated": False,
        "reactivationKind": "none",
        "roundTripVerified": False,
        "verifiedAttemptCount": len(prefs_attempts),
        "watchdogDetected": False,
    }
    if prefs_attempts:
        first_p = prefs_attempts[0]
        bb_p = first_p.get("backboardd", {})
        sync_p = bb_p.get("quartzCoreSync", [])
        c9c42_p = bb_p.get("quartzCore9c42", [])
        c9c42_all_p = c9c42_p + bb_p.get("quartzCoreResumed9c42", [])
        # Keep failed requests in the trace, but only successful calls establish a transition.
        rbs_p = [op for op in first_p.get("runningBoardLifecycle", []) if op["ok"]]
        watchdogs_p = [w for a in prefs_attempts for w in a.get("watchdogViolations", [])
                       if w["code"] == "0x8badf00d"]
        first_sync_bb_line = sync_p[0]["sendSyncLine"] if sync_p else None
        first_scanout_after_launch = next(
            ((line, seq) for line, seq in bb_scanouts if first_sync_bb_line and line > first_sync_bb_line),
            None,
        )
        launched_ok = bool(first_p.get("firstTaskNameReply", {}).get("live") and not watchdogs_p)
        first_frame_ok = bool(launched_ok and bool(sync_p) and bool(c9c42_p) and first_scanout_after_launch is not None)

        # Return to Home: must occur strictly AFTER Preferences first frame scanout.
        home_swipe = None
        launch_line = 0
        if first_scanout_after_launch is not None:
            launch_line, launch_seq = first_scanout_after_launch
            home_swipe = next((s for s in swipes if s["workerLine"] >= launch_line), None)
        suspends_p = [op for op in rbs_p if op["op"] == "suspend"]
        resumes_p = [op for op in rbs_p if op["op"] == "resume"]
        bg_roles_p = [op for op in rbs_p if op["op"] == "role" and op.get("role") == 6]
        fg_roles_p = [op for op in rbs_p if op["op"] == "role" and op.get("role") == 1]
        c9d0b_p = bb_p.get("quartzCore9d0b")
        post_launch_detach = bool(c9d0b_p and launch_line and c9d0b_p["receiveLine"] > launch_line)
        bg_evidence = bool(
            suspends_p or bg_roles_p or post_launch_detach or first_p.get("splashBoardSnapshot")
        )
        home_scanout = None
        if home_swipe is not None:
            home_scanout = next(
                ((line, seq) for line, seq in bb_scanouts if line > home_swipe["workerLine"] and seq > home_swipe["sequence"]),
                None,
            )
        returned_home = bool(first_frame_ok and home_swipe is not None and bg_evidence and home_scanout is not None)

        # Reactivation: strictly distinguish warm (same PID/version, single verified attempt)
        # vs cold relaunch (distinct second PID/version).
        reactivated = False
        reactivation_kind = "none"
        unexpected_term = _attempt_terminated_unexpectedly(first_p)
        if returned_home and not watchdogs_p:
            home_line, home_seq = home_scanout
            if len(prefs_attempts) == 1 and not _attempt_terminated_unexpectedly(first_p):
                # Warm reactivation on same PID & version: requires an observed RunningBoard
                # suspend or background role=6 drop, followed strictly later by a successful
                # RunningBoard resume or focal role=1 elevation, plus post-home QC sync/commit and scanout.
                bg_rbs_lines = [op["line"] for op in suspends_p + bg_roles_p]
                min_bg_rbs = min(bg_rbs_lines) if bg_rbs_lines else None
                warm_rbs = min_bg_rbs is not None and any(
                    op["line"] > min_bg_rbs for op in resumes_p + fg_roles_p
                )
                post_home_sync = [row for row in sync_p if row["receive9d09Line"] > home_line]
                post_home_commit = [row for row in c9c42_all_p if row["receiveLine"] > home_line]
                react_bb_line = (
                    post_home_sync[0]["sendSyncLine"] if post_home_sync else
                    (post_home_commit[0]["receiveLine"] if post_home_commit else None)
                )
                react_scanout = next(
                    ((line, seq) for line, seq in bb_scanouts if react_bb_line and line > react_bb_line and seq > home_seq),
                    None,
                )
                if warm_rbs and (post_home_sync or post_home_commit) and react_scanout is not None:
                    reactivated = True
                    reactivation_kind = "warm"
            elif len(prefs_attempts) >= 2:
                second_p = prefs_attempts[1]
                unexpected_term = _attempt_crashed_or_watchdog(first_p) or _attempt_terminated_unexpectedly(second_p)
                if (second_p["pid"] != first_p["pid"] or second_p["version"] != first_p["version"]):
                    bb_p2 = second_p.get("backboardd", {})
                    sync_p2 = bb_p2.get("quartzCoreSync", [])
                    c9c42_p2 = bb_p2.get("quartzCore9c42", [])
                    if (second_p.get("firstTaskNameReply", {}).get("live") and sync_p2 and c9c42_p2 and
                            not unexpected_term and
                            sync_p2[0]["receive9d09Line"] > home_line and c9c42_p2[0]["receiveLine"] > home_line):
                        react_bb_line = sync_p2[0]["sendSyncLine"]
                        react_scanout = next(
                            ((line, seq) for line, seq in bb_scanouts if line > max(home_line, react_bb_line) and seq > home_seq),
                            None,
                        )
                        if react_scanout is not None:
                            reactivated = True
                            reactivation_kind = "cold-relaunch"

        settings_rt.update(
            pid=first_p["pid"],
            version=first_p["version"],
            launched=launched_ok,
            firstFrameSynced=first_frame_ok,
            returnedToHome=returned_home,
            reactivated=reactivated,
            reactivationKind=reactivation_kind,
            roundTripVerified=bool(launched_ok and first_frame_ok and returned_home and reactivated and not watchdogs_p),
            watchdogDetected=bool(watchdogs_p),
            terminatedUnexpectedly=unexpected_term,
        )
        if settings_rt["roundTripVerified"]:
            settings_rt.update(homeSwipeLine=home_swipe["startupLine"], responseSequence=home_scanout[1])
    elif prefs_all:
        settings_rt["failedAttempts"] = len(prefs_all)
    result["settingsRoundTrip"] = settings_rt


def classify_runtime_exit(report):
    """Classify runtime exit deterministically from boot-shutdown trace or exit code/diagnostic."""
    shutdown = report.get("bootShutdown")
    exit_code = report.get("runtimeExitCode")
    timed_out = bool(report.get("timedOut"))
    diag = (report.get("runtimeDiagnostic") or {}).get("text", "")
    if shutdown:
        normal = shutdown["reason"] in ("window-close", "guest-exit") or (
            shutdown["reason"] == "test-stop" and report.get("bootTouchTest") is True)
        return {"category": shutdown["reason"],
                "clean": shutdown["exitCode"] == 0 and exit_code == 0 and normal,
                "exitCode": exit_code, "source": "boot-shutdown", "line": shutdown["line"]}
    if timed_out:
        return {"category": "collector-timeout", "clean": False, "exitCode": exit_code, "source": "collector"}
    if exit_code == 0:
        return {"category": "clean-exit", "clean": True, "exitCode": 0, "source": "exit-code"}
    if exit_code is None:
        return {"category": "not-run", "clean": False, "exitCode": None, "source": "exit-code"}
    if "guest wait exceeds execution budget" in diag or "guest reached execution deadline" in diag:
        category = "budget-timeout"
    elif "guest exceeded execution budget" in diag:
        category = "instruction-budget"
    elif "no system display frame submitted" in diag:
        category = "no-frame"
    elif "guest abort" in diag or "unexpected ARM64 exception" in diag:
        category = "guest-abort"
    elif exit_code == 125:
        category = "runtime-error-125"
    else:
        category = "unexpected-exit"
    return {"category": category, "clean": False, "exitCode": exit_code, "source": "diagnostic"}


def inspect_worker(path, pid, expected, via_proxy, scanout=None, *, window=False, contexts=None, queues=None,
                   task_names=None, window_input=None, data_dir=None):
    """Join each dyld registration only to the current image in this PID's file."""
    images, errors, waits = [], [], {}
    result = {"worker": f"workers/{path.name}", "images": images, "proxyVerified": False,
              "imageVerified": False, "pendingWaits": waits, "recentLookups": [], "recentErrors": errors}
    if not path.is_file():
        result["error"] = "Missing worker log"
        return result
    current = None
    milestones = {}
    target_index = 1 if via_proxy else 0
    names = (ApplicationTrace(expected, task_names) if task_names is not None and
             expected in (BOARD, RBS, BACK, *APP_PATHS) else None)
    track = expected in TARGETS.values() and path.name == f"{pid}.stderr.log"
    lsd = expected == SERVICES["com.apple.lsd"] and path.name == f"{pid}.stderr.log"
    opened, stores = {}, {}
    scanned, trims = {}, 0
    backboard = track and window and expected == TARGETS["com.apple.backboardd"]
    backlight = BacklightReads() if track and expected == TARGETS["com.apple.backboardd"] else None
    pending_wake = {}
    setup = button = None
    context = ContextTrace(expected == TARGETS["com.apple.SpringBoard"])
    icons = IconStateTrace() if context.client else None
    queue = HidQueueClient(milestones) if context.client else HidQueueServer()
    for number, line in trace_lines(path):
        if not line:
            continue
        if names:
            names.observe(number, line, current and current["dyldLine"] and len(images) == target_index + 1, waits)
        preview = line
        if ".csstore" in line:
            preview = re.sub(r"/InternalDaemon/[^/\s]+/", "/InternalDaemon/<container>/", line)
        clue = {"line": number, "text": "window-hid" if "window-hid " in line else
                "window-power" if "window-power " in line else preview[-360:]}
        if line == scanout:
            # Other sequences can be present, but only one exact handoff
            # between this image's dyld registration and its end is valid.
            valid = (track and current and current["dyldLine"] and len(images) == target_index + 1 and
                     "exit" not in result and "stop" not in milestones and "scanoutLine" not in result)
            result["scanoutLine"] = number if valid else None
        if line.startswith("system-image"):
            current = None
            waits.clear()
            result["recentLookups"].clear()
            marker = IMAGE.fullmatch(line)
            if not marker:
                result["error"] = "Malformed system-image marker"
                continue
            current = dict(zip(("pid", "parent", "uid", "gid", "version", "platform"),
                               map(int, marker.groups()[:6])))
            current.update(line=number, path=marker[7], dyldLine=None)
            images.append(current)
        elif (backboard and current and len(images) == target_index + 1 and
              line.startswith(("window-hid pid=", "window-power pid="))):
            # The host binds the device after the image marker and before dyld.
            device = WINDOW_DEVICE.fullmatch(line)
            power = line.startswith("window-power ")
            previous = button if power else setup
            if (previous is None and device and not current["dyldLine"] and
                    device[1] == str(pid) and device[2] == str(current["version"])):
                value = WindowHidSetup(device[3], number, button=power)
            else:
                value = False  # Ambiguous or misplaced identity.
            if power:
                button = value if setup and value and setup.device != value.device else False
            else:
                setup = value
        elif current and not current["dyldLine"] and (match := DYLD.match(line)):
            if int(match[1], 16) == pid:
                current["dyldLine"] = number
        elif lsd and current and current["dyldLine"] and len(images) == target_index + 1:
            if STOP.fullmatch(line) or " exit[1] " in line:
                lsd = False
            elif " open[5] " in line or " open_nocancel[398] " in line:
                if match := LS_INFO_OPEN.fullmatch(line):
                    root, bundle = match.groups()
                    if bundle.endswith(LS_BUNDLE_ROOTS[root]):
                        scanned.setdefault(root, {}).setdefault(bundle, number)
                if match := APP_OPEN.fullmatch(line):
                    field = "infoLine" if match[2] == "Info.plist" else "executableLine"
                    opened.setdefault(match[1], {}).setdefault(field, number)
            elif LS_TRIM.fullmatch(line):
                trims += 1
            elif match := LS_RENAME.fullmatch(line):
                scope = "systemDataOnly" if match["system"] else "main"
                stores[scope] = number, match["store"]
        elif track and current and current["dyldLine"] and len(images) == target_index + 1:
            if "exit" not in result and "stop" not in milestones:
                context.observe(number, line, waits)
                queue.observe(number, line)
                if icons:
                    icons.observe(number, line)
            window_hid = (backboard and "exit" not in result and "stop" not in milestones and
                          current["uid"] == current["gid"] == 501 and current["version"] > 1)
            if window_hid and window_input:
                window_input.observe(number, line)
            if (window_hid and setup and "queueRegistered2867Line" in setup.lines and
                    line.startswith("window-hid contact ") and (contact := WINDOW_CONTACT.fullmatch(line))):
                contacts = milestones.setdefault("windowHidContacts", [])
                if len(contacts) < 64:
                    contacts.append({"line": number, "phase": int(contact[1]),
                                     "intervalMs": int(contact[2]), "lagMs": int(contact[3])})
            if window_hid and line.startswith(("window-hid queue-", "window-power queue-")):
                # The plugin owns a single queue. A malformed, superseded or
                # unmatched marker cannot acknowledge a previous wake.
                power = line.startswith("window-power ")
                previous = pending_wake.pop(power, None)
                registered = button and "queueRegistered2867Line" in button.lines
                if (not power or registered) and (marker := WINDOW_QUEUE.fullmatch(line)):
                    if marker[1] == "wake":
                        samples = milestones.setdefault("windowPowerQueueWake" if power else "windowHidQueueWake", [])
                        if len(samples) < 16:
                            samples.append({"line": number})
                            pending_wake[power] = marker[2], samples[-1]
                    elif previous and previous[0] == marker[2]:
                        previous[1]["drainedLine"] = number
                if window_input and setup and "queueRegistered2867Line" in setup.lines:
                    window_input.queue(power, previous, pending_wake.get(power))
            record_milestone(milestones, number, line, setup=setup, button=button, window_hid=window_hid,
                             backlight=backlight if "exit" not in result else None)
        elif expected in APP_PATHS and current and current["dyldLine"] and len(images) == target_index + 1:
            if "stop" not in milestones and (stop := STOP.fullmatch(line)):
                milestones["stop"] = {"line": number, "pc": "0x" + stop[1], "frames": []}
        if "boot-lookup=" in line:
            result["recentLookups"].append(clue)
            del result["recentLookups"][:-5]
        if " exit[1] " in line:
            result["exit"] = clue
        if match := re.search(r"-> waiting thread=(\d+)", line):
            waits[match[1]] = clue
        if match := re.search(r"resumed thread=(\d+)", line):
            waits.pop(match[1], None)
        if "-> errno " in line or line.startswith(("iuwp:", "system child:")):
            errors.append(clue)
            del errors[:-5]
        result["lastLine"] = clue

    # A successful proxy, an execve request and a marker without guest dyld
    # activity are separate checkpoints. None implies the next one.
    if not images or "error" in result:
        return result
    for image in images:
        if image["pid"] != pid or image["parent"] != 1 or image["version"] == 0:
            result["error"] = "Worker identity mismatch"
            return result
    if via_proxy:
        first = images[0]
        result["proxyVerified"] = first["path"] == PROXY and first["platform"] == 1 and bool(first["dyldLine"])
        if not result["proxyVerified"] or len(images) < 2 or images[1]["version"] <= first["version"]:
            return result
    target = images[target_index]
    result["imageVerified"] = target["path"] == expected and target["platform"] == 1 and bool(target["dyldLine"])
    if names and result["imageVerified"] and len(images) == target_index + 1:
        names.register(task_names, images, target)
    if result["imageVerified"] and target["uid"] == target["gid"] == 501:
        # Keep lsd file access separate from strings seen in the final stores.
        if scanned:
            result["bundleScans"] = {
                root: dict(distinctInfoPlists=len(entries), firstLine=min(entries.values()),
                           lastNewLine=max(entries.values()))
                for root, entries in scanned.items()
            }
            if "Applications" in scanned:
                result["applicationScan"] = dict(result["bundleScans"]["Applications"], idleTrims=trims)
        if stores:
            result["cacheRenameLines"] = {scope: pair[0] for scope, pair in stores.items()}
        if opened:
            result["applicationOpens"] = opened
        if path.parent.name == "workers":
            if data_dir is None:
                data_dir = path.parent.parent / "var"
            for scope, (number, store) in stores.items():
                if apps := application_cache_markers(data_dir, store):
                    result.setdefault("applicationCacheMarkers", {})[scope] = {"renameLine": number, "apps": apps}
    if result["imageVerified"] and expected in APP_PATHS and "stop" in milestones:
        result["milestones"] = milestones
    if result["imageVerified"] and track:
        if setup and "match2884Line" in setup.lines:
            milestones["windowHidSetup"] = setup.lines
        if button and "open2862Line" in button.lines:
            milestones["windowPowerSetup"] = button.lines
        if target["uid"] == target["gid"] == 501 and 1 < pid <= 0xffffffff and 1 < target["version"] <= 0xffffffff:
            if backlight and backlight.lines:
                milestones["backlightReads"] = backlight.lines
            if icons and icons.saves:
                milestones["iconStateSaves"] = icons.saves
            if icons and icons.loaded:
                milestones["iconStateLoad"] = icons.loaded
            if context.rows:
                milestones["quartzCore9d0a"] = context.rows
            identity = (pid, target["version"])
            if queues is not None:
                queues[identity] = None if identity in queues else queue
            if contexts is not None:
                contexts[identity] = None if identity in contexts else context
        result["milestones"] = milestones
    return result


def trace_lines(path):
    # Guest writes can contain form feeds and bare CRs. Count physical log
    # lines just as a search for the evidence in the raw file would.
    with path.open(encoding="utf-8", errors="replace", newline="\n") as stream:
        for number, raw in enumerate(stream, 1):
            yield number, raw.rstrip("\r\n")


def application_attempt(applications, jobs, number, line):
    # launchd can interleave multiple jobs for one bundle. Keep its failures
    # separate from the syscall evidence. Never retain argv or container paths.
    if job := UIKIT_JOB_SUCCESS.fullmatch(line):
        pid = int(job[2])
        jobs[pid] = (job[1], number) if pid not in jobs else None
        return
    if job := UIKIT_JOB_FAILURE.fullmatch(line):
        bundle, path, code = job.groups()
        if APP_PATHS.get(path) == bundle:
            app = applications.setdefault(bundle, {"path": path, "attempts": []})
            app.setdefault("launchdFailures", []).append({"line": number, "errno": int(code, 16)})
        return
    if not (spawn := UIKIT_SPAWN.fullmatch(line)) or not (bundle := APP_PATHS.get(spawn[1])):
        return
    fields = spawn[2].split()
    if ([f for f in fields if f.startswith("spawn-launch=")] != ["spawn-launch=3"] or
            any(f.startswith(("pc=", "path=", "pid=", "host-pid=")) for f in fields)):
        return
    attempt = {"spawnLine": number}
    if spawn[3]:
        attempt.update(errno=int(spawn[3], 16), failure="spawn")
        for field in fields:
            if policy := re.fullmatch(r"unsupported-spawn-policy=([a-z-]{1,64})", field):
                attempt.update(failure="unsupportedPolicy", policy=policy[1])
            elif field in ("app-container=home-mismatch", "app-container=rejected"):
                attempt["failure"] = field
    else:
        tags = [f for f in fields if f.startswith(("app-container=", "system-application-image-category="))]
        if tags not in (["app-container=matched", "system-application-image-category=14"],
                        ["app-container=none", "system-application-image-category=14"]):
            return
        attempt.update(pid=int(spawn[4]), imageVerified=False)
    app = applications.setdefault(bundle, {"path": spawn[1], "attempts": []})
    app["attempts"].append(attempt)


def verify_applications(folder, applications, jobs, ambiguous, task_names=None):
    for bundle, app in applications.items():
        for attempt in app["attempts"]:
            pid = attempt.get("pid")
            job = jobs.get(pid)
            if (not job or pid in ambiguous or not 1 < pid <= 0xffffffff or
                    job[0] != bundle or job[1] <= attempt["spawnLine"]):
                continue
            attempt["launchdLine"] = job[1]
            worker = inspect_worker(folder / f"workers/{pid}.stderr.log", pid, app["path"], False, task_names=task_names)
            if not worker["imageVerified"] or len(worker["images"]) != 1:
                continue
            image = worker["images"][0]
            if (image["uid"] == image["gid"] == 501 and 1 < image["version"] <= 0xffffffff and
                    ("exit" not in worker or worker["exit"]["line"] > image["dyldLine"])):
                attempt.update(imageVerified=True, worker=worker["worker"], version=image["version"],
                               imageLine=image["line"], dyldLine=image["dyldLine"])
                if "exit" in worker:
                    attempt["exit"] = worker["exit"]
                if "stop" in worker.get("milestones", {}):
                    attempt["stop"] = worker["milestones"]["stop"]


def direct_keybag_launches(folder, service, spawns, ambiguous):
    """24C69 runs keybagd directly before launching its separate user-domain job."""
    labelled = {attempt["pid"] for attempt in service["attempts"]}
    for pid, (program, number) in spawns.items():
        if program != service["path"] or pid <= 1 or pid in ambiguous or pid in labelled:
            continue
        worker = inspect_worker(folder / f"workers/{pid}.stderr.log", pid, program, False)
        if not worker["imageVerified"] or len(worker["images"]) != 1:
            continue
        image = worker["images"][0]
        if image["uid"] or image["gid"]:
            continue
        # Do not copy diagnostic output, file names or IPC payloads from this worker.
        record = dict(pid=pid, version=image["version"], spawnLine=number,
                      imageLine=image["line"], dyldLine=image["dyldLine"])
        exit_call = worker.get("exit")
        if exit_call and exit_call["line"] > image["dyldLine"]:
            status = re.fullmatch(r"pc=[0-9a-f]{1,16} exit\[1\] ([0-9a-f]{1,2}) -> 0", exit_call["text"])
            if status:
                record.update(exitLine=exit_call["line"], exitCode=int(status[1], 16))
        service.setdefault("directLaunches", []).append(record)


def record_window_timing(result, timing, mode, start, end, scans, swipe_ticks):
    """Join Windows ticks only to verified backboardd frames and a specific F8 action."""
    paint = result.get("windowPaint", {})
    if not paint.get("verified") or start is None or end is None:
        return
    first = tuple(paint[key] for key in ("pid", "version", "token", "surface", "sequence"))
    frames = {}
    for line, stamp, tick in scans:
        if stamp[:2] != first[:2]:
            continue
        if stamp[4] in frames or not start <= tick <= end:
            return
        frames[stamp[4]] = (line, stamp, tick)
    initial = frames.get(first[4])
    if not initial or initial[1] != first or initial[0] >= paint["startupLine"]:
        return
    timing.update(windowClockSource="GetTickCount64", firstWindowPaintMs=initial[2] - start)
    swipes = result.get("windowSwipes", [])
    if not swipes:
        return
    if mode == "manual":
        action = swipes[0]
        response = result["firstBootReadiness"]["setupLifecycle"].get("responseSequence")
    elif mode in ("skip-setup", "reuse-data"):
        trip = result["settingsRoundTrip"]
        action = next((s for s in swipes if s["startupLine"] == trip.get("homeSwipeLine")), None)
        response = trip.get("responseSequence")
    else:
        return
    if action is None:
        return
    sent = swipe_ticks.get(action["startupLine"])
    source = frames.get(action["sequence"])
    if (sent is None or not source or source[0] >= action["startupLine"]
            or not initial[2] <= source[2] <= sent <= end):
        return
    timing.update(firstInputMs=sent - start, action="setup-swipe" if mode == "manual" else "settings-to-home")
    frame = frames.get(response)
    if frame and frame[0] > action["startupLine"] and response > action["sequence"] and frame[2] >= sent:
        timing.update(firstGuestResponseMs=frame[2] - start, operable=True)


def inspect_boot(folder, identifiers, display=None, *, window=False, capture_window=False, installed=None,
                 data_dir=None, timing=None, mode=None, start_tick=None, end_tick=None):
    # Firmware labels extend the observation set. Built-in image expectations
    # and the first-boot readiness criteria must remain independent of it.
    expected = {**(installed or {}), **SERVICES}
    services = {name: {"path": path, "attempts": [], "launchdErrors": [], "imageVerified": False}
                for name, path in expected.items()}
    result = {"services": services, "applications": {}}
    signal_exits = {}
    sandbox_exits = {}
    diagnostics = []
    spawns = {}
    app_jobs, ambiguous = {}, set()
    panels = []
    captures = []
    shortcuts = []
    scans, swipe_ticks = [], {}
    panel_prefix = "system-paint " if window else "system-panel "
    for number, line in trace_lines(folder / "startup.stderr.log"):
        if line in ("service-registration ready", "service-registration unsupported", "service-registration mismatch"):
            result["serviceRegistration"] = {"status": line.split()[1]}
        elif line.startswith("service-registration applied "):
            match = re.fullmatch(r"service-registration applied definitions=(\d{1,4}) removed=(\d{1,4}) "
                                 r"deletions=(\d{1,5}) device-tree=([01]) seymour=([01])", line)
            if match:
                keys = ("definitions", "removed", "deletions", "deviceTree", "seymour")
                result["serviceRegistration"] = dict(zip(keys, map(int, match.groups())), status="applied")
        elif line == "service-policy enabled=1":
            result["servicePolicyEnabled"] = True
        elif line in ("service-policy activations=24C69", "service-policy activations=unsupported"):
            result["servicePolicyActivations"] = line.split("=", 1)[1]
        elif line.startswith(("service-policy unresolved=", "service-policy demand=")):
            match = re.fullmatch(r"service-policy (unresolved|demand)=([a-zA-Z0-9_.+-]{1,255})", line)
            if match:
                field = "servicePolicyDemand" if match[1] == "demand" else "servicePolicyUnresolved"
                counts = result.setdefault(field, {})
                counts[match[2]] = counts.get(match[2], 0) + 1
        elif line.startswith("service-policy label="):
            match = re.fullmatch(r"service-policy label=([a-zA-Z0-9_.+-]+) removed=([01]) deferred=(0|2|4|8)", line)
            if match:
                field = "servicePolicyRemoved" if match[2] == "1" else "servicePolicyDeferred"
                counts = result.setdefault(field, {})
                counts[match[1]] = counts.get(match[1], 0) + 1
        if line.startswith("idle-exit-"):
            if line == "idle-exit-policy enabled=1":
                result["idleExitEnabled"] = True
            elif match := re.fullmatch(r"idle-exit-reaped pid=(\d+) status=(\d+)", line):
                result.setdefault("idleExitReaps", []).append(
                    {"pid": int(match[1]), "status": int(match[2]), "line": number})
            elif line.startswith("idle-exit-request pid="):
                result["idleExitRequests"] = result.get("idleExitRequests", 0) + 1
        if "Ignoring disabled state because DisableAllowed=false: " in line:
            result.setdefault("ignoredServiceOverrides", []).append(line.rsplit(": ", 1)[-1])
        if window and len(shortcuts) < 16 and line.startswith("window-hid swipe-up "):
            if match := re.fullmatch(r"window-hid swipe-up sequence=([1-9][0-9]{0,9})(?: tick=(\d{1,20}))?", line):
                shortcuts.append((number, int(match[1])))
                if match[2]:
                    swipe_ticks[number] = int(match[2])
        if window and timing is not None and line.startswith("window-scanout "):
            if match := WINDOW_SCANOUT.fullmatch(line):
                scans.append((number, tuple(map(int, match.groups()[:5])), int(match[6])))
        if window and line.startswith("window-power short-press "):
            if match := WINDOW_POWER_PRESS.fullmatch(line):
                presses = result.setdefault("windowPowerPresses", [])
                if len(presses) < 16:
                    presses.append({"startupLine": number, "sequence": int(match[1])})
        if line.startswith("boot-shutdown "):
            if (match := BOOT_SHUTDOWN.fullmatch(line)) and match[1] in BOOT_SHUTDOWN_REASONS:
                result["bootShutdown"] = {"line": number, "reason": match[1], "exitCode": int(match[2])}
        if "failed to find AppleKeyStore service" in line and LAUNCHD_NO_AKS.search(line):
            result.setdefault("launchdAppleKeyStoreMissingLine", number)
        if capture_window and line.startswith("system-panel ") and len(captures) < 2:
            captures.append((number, PANEL.fullmatch(line)))
        if display and line.startswith(panel_prefix) and len(panels) < 2:
            panels.append((number, PANEL.fullmatch("system-panel " + line[len(panel_prefix):])))
        if "child-table-full=" in line or "unsupported-spawn-" in line:
            diagnostics.append(line)
        if "UIKitApplication:" in line or ("posix_spawn[244]" in line and "path=/Applications/" in line):
            application_attempt(result["applications"], app_jobs, number, line)
        if line.endswith(" getpid[20] -> 1") and line.startswith("pc="):
            result.setdefault("launchdPidLine", number)
        if "hello, launchd UUID: " in line and "com.apple.xpc.launchd|" in line:
            if line.split("hello, launchd UUID: ")[-1].strip().lower() in identifiers:
                result.setdefault("launchdUUIDLine", number)
        if line.startswith("iuwp:"):
            result["runtimeDiagnostic"] = {"line": number, "text": line[-360:]}
        if "posix_spawn[244]" in line and (spawn := SPAWN.match(line)):
            if int(spawn[2]) in spawns:
                ambiguous.add(int(spawn[2]))
            spawns[int(spawn[2])] = (spawn[1], number)
        if "com.apple.xpc.launchd|" not in line or not (event := SERVICE.search(line)):
            continue
        label, pid, level, message = event.groups()
        if (level == "Error" and message.startswith("Could not import service from caller: ") and
                "caller = launchd[1], error = 138:" in message):
            result.setdefault("hardwareRejectedServices", {}).setdefault(label, number)
        # Count launchd observations even for jobs outside the tracked set.
        # Proxy and service notices can both refer to the same exit.
        crash = None
        if pid and "OS_REASON_SANDBOX" in message and re.fullmatch(
                r"(?:(?:xpcproxy|service) )?exited due to OS_REASON_SANDBOX(?: \| .*)?", message):
            sandbox_exits.setdefault((label, int(pid)), dict(
                label=label, pid=int(pid), line=number,
                profileNotFound=message.endswith(f" | {label}: profile not found")))
        if pid and "exited due to SIG" in message:
            crash = re.fullmatch(r"(?:(?:xpcproxy|service) )?exited due to "
                                 r"(SIG(?:TRAP|ABRT|BUS|ILL|SEGV|FPE|SYS|KILL))(?:, ran for \d+ms)?", message)
            if crash:
                signal_exits.setdefault((label, int(pid)), dict(label=label, pid=int(pid),
                                                                signal=crash[1], line=number))
        if label not in services:
            continue
        service = services[label]
        if level in ("Error", "Emergency") or "spawn failed" in message:
            service["launchdErrors"].append({"line": number, "text": message[:360]})
            del service["launchdErrors"][:-5]
        if crash and crash[1] != "SIGKILL":
            for attempt in reversed(service["attempts"]):
                if attempt["pid"] == int(pid):
                    attempt.setdefault("crashSignal", {"signal": crash[1], "line": number})
                    break
        if pid and message in (f"xpcproxy spawned with pid {pid}", f"service spawned with pid {pid}"):
            service["attempts"].append({"pid": int(pid), "launchdLine": number,
                                        "viaProxy": message.startswith("xpcproxy")})

    result["launchdSignalExits"] = list(signal_exits.values())
    result["launchdSandboxExits"] = list(sandbox_exits.values())
    result["spawnDiagnostics"] = spawn_diagnostics("\n".join(diagnostics))
    result["launchdVerified"] = "launchdPidLine" in result and "launchdUUIDLine" in result
    task_names = {}
    if result["launchdVerified"]:
        verify_applications(folder, result["applications"], app_jobs, ambiguous, task_names)
        direct_keybag_launches(folder, services["com.apple.mobile.keybagd"], spawns, ambiguous)
    backboard = services["com.apple.backboardd"]
    scanout = window_input = None
    contexts, queues = {}, {}
    if len(panels) == 1 and panels[0][1]:
        scanout = panels[0][1][0].replace("system-panel ", "system-scanout ", 1)
        if window:
            window_input = WindowInputTrace(panels[0][1], shortcuts)
    # Read guest files only from this boot's mounted /var. A separate data
    # volume can be fresh or reused and need not be inside the evidence folder.
    if data_dir is None:
        data_dir = folder / "var"
    for service in services.values():
        for attempt in service["attempts"]:
            pid, proxy = attempt["pid"], attempt["viaProxy"]
            program, attempt["spawnLine"] = spawns.get(pid, (None, None))
            if pid in ambiguous or not result["launchdVerified"] or program != (PROXY if proxy else service["path"]):
                attempt.update(imageVerified=False, proxyVerified=False,
                               error="Missing matching launchd identity or successful spawn")
                continue
            attempt.update(inspect_worker(folder / f"workers/{pid}.stderr.log", pid, service["path"], proxy,
                                          scanout if service is backboard else None, window=window,
                                          contexts=contexts, queues=queues, task_names=task_names, data_dir=data_dir,
                                          window_input=window_input if window_input and pid == window_input.pid
                                          else None))
            service["imageVerified"] |= attempt["imageVerified"]
    correlate_task_names(result["applications"], task_names, ambiguous)
    correlate_transactions(result["applications"], task_names, ambiguous)
    correlate_contexts(contexts)
    correlate_queues(queues)
    for attempt in services["com.apple.SpringBoard"]["attempts"]:
        milestones = attempt.get("milestones", {})
        observed = {name: save["last"]["bytes"] for name, save in milestones.get("iconStateSaves", {}).items()}
        if load := milestones.get("iconStateLoad"):
            observed.setdefault("IconState.plist", load["bytes"])
        for name, size in observed.items():
            if position := preferences_location(data_dir, name, size):
                result.setdefault("preferencesInFinalIconState", {})[name] = position
    result["targetImagesVerified"] = all(services[label]["imageVerified"] for label in TARGETS)
    if display:
        result["windowPaint" if window else "panelOutput"] = inspect_panel(
            folder, display, panels, backboard["attempts"], window=window)
        if window_input:
            window_input.report(result)
        if window and capture_window:
            # Scanout was matched against the paint above. Do not borrow
            # that identity for an earlier frame skipped by the desktop.
            if (result["windowPaint"]["verified"] and len(captures) == 1 and captures[0][1] and
                    captures[0][0] < panels[0][0] and captures[0][1].groups() == panels[0][1].groups()):
                result["panelOutput"] = inspect_panel(folder, display, captures, backboard["attempts"])
            else:
                result["panelOutput"] = {"verified": False, "error": "No unique capture matching first paint"}
    correlate_lifecycle(result, task_names, ambiguous)
    if window and timing is not None:
        record_window_timing(result, timing, mode, start_tick, end_tick, scans, swipe_ticks)
    return result


def boot_clock_divisor(value):
    if not value.isascii() or not value.isdecimal() or not 1 <= int(value) <= 64:
        raise argparse.ArgumentTypeError("expected a decimal integer from 1 to 64")
    return int(value)


def _volume_lock_path(data):
    normalized = os.path.normcase(os.path.realpath(data))
    digest = sha256(normalized.encode("utf-8", errors="surrogateescape")).hexdigest()[:24]
    return Path(tempfile.gettempdir()) / f"iuwp-data-lock-{digest}.lock"


@contextmanager
def lock_system_data(data):
    """Hold a non-blocking exclusive OS lock so two sessions cannot write one data volume concurrently."""
    lock_path = _volume_lock_path(data)
    handle = lock_path.open("a+b")
    locked = False
    try:
        handle.seek(0, os.SEEK_END)
        if handle.tell() == 0:
            handle.write(b"\0")
            handle.flush()
        handle.seek(0)
        if os.name == "nt":
            import msvcrt
            try:
                msvcrt.locking(handle.fileno(), msvcrt.LK_NBLCK, 1)
            except OSError as error:
                raise RuntimeError(f"system data volume is already locked by another session: {data}") from error
        else:
            import fcntl
            try:
                fcntl.flock(handle.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
            except OSError as error:
                raise RuntimeError(f"system data volume is already locked by another session: {data}") from error
        locked = True
        yield lock_path
    finally:
        if locked:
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
        handle.close()


_BUDDY_PREFS = "mobile/Library/Preferences/com.apple.purplebuddy.plist"
_MIGRATION_PREFS = "mobile/Library/Preferences/com.apple.migration.plist"
_SPRINGBOARD_PREFS = "Managed Preferences/mobile/com.apple.springboard.plist"


def _setup_preferences(root, *, home=False):
    prefs = {
        _BUDDY_PREFS: {
            "SetupDone": True,
            "SetupFinishedAllSteps": True,
            "SetupState": "SetupUsingAssistant",
            "SetupVersion": 11,
            "SetupLastExit": datetime(2026, 12, 1, 0, 0, 0),
            "setupMigratorVersion": 13,
        },
    }
    if home:
        prefs[_BUDDY_PREFS].update(ForceNoBuddy=True, HSA2UpgradeMiniBuddy3Ran=True,
                                   PaymentMiniBuddy4Ran=True, Language="en-US", Locale="en_US")
    system_version = root / "System/Library/CoreServices/SystemVersion.plist"
    if system_version.is_file():
        with system_version.open("rb") as stream:
            build_version = plistlib.load(stream).get("ProductBuildVersion")
        if isinstance(build_version, str) and build_version:
            prefs[_MIGRATION_PREFS] = {
                "DMLastMigrationResults": {"buildVersion": build_version, "success": True},
                "DMUserDataDisposition": {
                    "EraseIsRapidReturnToService": False,
                    "SyntheticDidUpgrade": False,
                    "buildVersion": build_version,
                },
                "LastSystemVersion": build_version,
            }
    return prefs


def seed_idroid_home(root, data):
    """Mirror iPhone fwprep's completed Setup and managed SpringBoard defaults."""
    import idroid_services
    prefs = _setup_preferences(root, home=True)
    if _MIGRATION_PREFS not in prefs and not os.path.lexists(data / _MIGRATION_PREFS):
        raise ValueError("missing ProductBuildVersion for iDroid migration record")
    buddy = prefs[_BUDDY_PREFS]
    # Migrators may rewrite Setup's completion flags. Keep an existing locale
    # and migration history when upgrading a marked volume via the daily launcher.
    locale = {key: buddy.pop(key) for key in ("Language", "Locale")}
    idroid_services.merge_preferences(data, _BUDDY_PREFS, buddy, defaults=locale)
    if _MIGRATION_PREFS in prefs:
        idroid_services.merge_preferences(data, _MIGRATION_PREFS, prefs[_MIGRATION_PREFS], create_only=True)
    idroid_services.merge_preferences(data, _SPRINGBOARD_PREFS, {
        "SBDontLockEver": True, "SBDisableHomeButtonDoublePress": True,
    }, remove=("SBAlwaysRenderSystemApertureFillOnGPU",), retire_true=("SBDisallowGlassTime",))
    return sorted([*prefs, _SPRINGBOARD_PREFS])


def prepare_idroid_data(root, data, mode, reuse=False):
    """Shared by the daily launcher and new Phase 5A volumes, never measurement-only reuse."""
    import idroid_services
    if not reuse:
        with (data / idroid_services.BOOT_MODE).open("x", encoding="ascii") as marker:
            marker.write(mode + "\n")
    persona = idroid_services.seed_data_volume(data)
    staged = idroid_services.stage_system_apps(root, data) if not reuse and mode == "skip-setup" else []
    if mode == "skip-setup":
        idroid_services.stage_widget_intents(root, data)
    home = seed_idroid_home(root, data) if mode == "skip-setup" else []
    idroid_services.seed_display_preferences(data)
    return home, persona, staged


def idroid_setup_flags(data):
    """Read the actual pre-boot flags, including volumes that predate the mode marker."""
    import idroid_services
    path = idroid_services.volume_path(data, _BUDDY_PREFS)
    if not os.path.lexists(path):
        return {}
    if not path.is_file() or path.stat().st_size > 4 << 20:
        raise ValueError("invalid iDroid Setup preferences")
    prefs = plistlib.loads(path.read_bytes())
    if not isinstance(prefs, dict):
        raise ValueError("invalid iDroid Setup preferences")
    return {key: prefs[key] for key in ("SetupDone", "SetupFinishedAllSteps", "ForceNoBuddy")
            if isinstance(prefs.get(key), bool)}


def seed_skip_setup_prefs(root, data):
    """Minimal full-profile Setup completion, without lock screen or rendering changes."""
    prefs = _setup_preferences(root)
    for relative, payload in prefs.items():
        destination = data / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        with destination.open("xb") as stream:
            plistlib.dump(payload, stream, fmt=plistlib.FMT_BINARY)
    return sorted(prefs)


def _load_system_ipa():
    tools_root = str(Path(__file__).resolve().parents[1])
    if tools_root not in sys.path:
        sys.path.insert(0, tools_root)
    from tools import system_ipa
    return system_ipa


if os.name == "nt":
    import ctypes
    host_tick = ctypes.WinDLL("kernel32").GetTickCount64
    host_tick.restype = ctypes.c_uint64
else:
    def host_tick():
        return None


def main(argv=None):
    request_tick = host_tick()
    request_start_ns = time.monotonic_ns()
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("sysroot", type=Path)
    parser.add_argument("--host", type=Path, default=default_host())
    parser.add_argument("--host-model", type=str.strip, help="Windows machine label for the report")
    parser.add_argument("--guest-model", type=str.strip, help="iOS device and board label for the report")
    parser.add_argument("--boot-mode", choices=("manual", "skip-setup", "reuse-data"),
                        help="manual Setup, skip-setup (default for iDroid), or reuse-data without re-seeding")
    parser.add_argument("--data-dir", type=Path,
                        help="existing guest data volume to reuse (required for --boot-mode reuse-data)")
    parser.add_argument("--fresh-data-dir", type=Path,
                        help="create the guest data volume separately from evidence on a new path")
    parser.add_argument("--network", choices=("off", "loopback", "client"), default="off",
                        help="guest network mode (default off; scaled clocks require off)")
    parser.add_argument("--evidence-dir", type=Path, required=True, help="new directory outside the firmware")
    parser.add_argument("--timeout-ms", type=int, help="host execution timeout in milliseconds (default 120000)")
    parser.add_argument("--instruction-limit", type=int, help="guest instruction budget (default 2000000000)")
    parser.add_argument("--unlimited", action="store_true",
                        help="run a window without time or instruction limits (requires --window)")
    parser.add_argument("--boot-process-limit", type=int, default=24)
    parser.add_argument("--boot-cpu-headroom", action="store_true",
                        help="opt in to translator thread placement for expanded eight-CPU x64 boots")
    parser.add_argument("--boot-metrics", action="store_true",
                        help="diagnostic host timings without per-call trace (not eligible for acceptance)")
    parser.add_argument("--boot-clock-divisor", type=boot_clock_divisor, action="append", metavar="N",
                        help="divide the guest boot clock by N (1..64, default 1). Host timeouts use real time.")
    parser.add_argument("--display", metavar="WIDTHxHEIGHT[@SCALE]")
    parser.add_argument("--gpu-mode", choices=poster_cache.GPU_MODES, action="append",
                        help="GPU policy (default full). apps and services use a CPU window server")
    display_mode = parser.add_mutually_exclusive_group()
    display_mode.add_argument("--window", action="store_true",
                              help="show the boot display in a window (requires --display)")
    display_mode.add_argument("--boot-touch-test", action="store_true",
                              help="run headless touch diagnostics in the evidence directory (requires --display)")
    parser.add_argument("--capture-window-frame", action="store_true",
                        help="also save the first nonuniform compositor frame and compare its stamp to the first paint")
    parser.add_argument("--prepare-log-dirs", action="store_true",
                        help="create empty diagnostics and launchd log directories on the new data volume")
    parser.add_argument("--prepare-user-dirs", action="store_true",
                        help="create empty home and session directories for guest-generated test data")
    parser.add_argument("--prepare-bgra8", action="store_true",
                        help="disable deep framebuffer without changing the selected boot mode")
    parser.add_argument("--prepare-home-prefs", action="store_true",
                        help="diagnostic only: seed purplebuddy and SpringBoard managed preferences to boot directly "
                             "to the Home Screen with 8-bit BGRA framebuffer")
    parser.add_argument("--track-installed-daemons", action="store_true",
                        help="correlate installed LaunchDaemons with spawn, worker image and dyld evidence")
    parser.add_argument("--disable-missing-jobs", action="store_true",
                        help="diagnostic only: seed disabled.plist for jobs missing from this extracted sysroot")
    parser.add_argument("--service-profile", choices=("full", "idroid"),
                        help="default: idroid on an isolated volume. Use full for the original service inventory")
    parser.add_argument("--idle-exit", action="store_true",
                        help="also test cooperative iDroid idle exit with the full service inventory")
    parser.add_argument("--system-env", action="append", default=[], metavar="NAME=VALUE",
                        help="boot-wide environment entry forwarded to iuwp --boot --system-env")
    args = parser.parse_args(argv)
    if args.gpu_mode and len(args.gpu_mode) != 1:
        parser.error("--gpu-mode may only be specified once")
    gpu_mode = args.gpu_mode[0] if args.gpu_mode else "full"
    # The explicit missing-files diagnostic supplies its own disabled database.
    if args.service_profile is None:
        args.service_profile = "full" if args.disable_missing_jobs else "idroid"
    if args.service_profile == "idroid" and args.disable_missing_jobs:
        parser.error("--service-profile idroid cannot be combined with --disable-missing-jobs")
    if args.service_profile == "idroid" and args.boot_mode is None and not args.prepare_home_prefs:
        args.boot_mode = "skip-setup"
    if args.host_model == "" or args.guest_model == "":
        parser.error("model labels cannot be blank")
    if args.boot_clock_divisor and len(args.boot_clock_divisor) > 1:
        parser.error("--boot-clock-divisor may only be specified once")
    divisor = args.boot_clock_divisor[0] if args.boot_clock_divisor else 1
    if divisor > 1 and args.network != "off":
        parser.error("scaled --boot-clock-divisor requires --network off")
    if args.boot_mode == "reuse-data":
        if not args.data_dir or args.fresh_data_dir:
            parser.error("--boot-mode reuse-data requires --data-dir and forbids --fresh-data-dir")
        if (args.prepare_log_dirs or args.prepare_user_dirs or args.prepare_bgra8 or
                args.prepare_home_prefs or args.disable_missing_jobs):
            parser.error("--boot-mode reuse-data cannot modify or re-seed an existing data volume")
    elif args.data_dir:
        parser.error("--data-dir requires --boot-mode reuse-data")
    if args.boot_mode in ("manual", "skip-setup") and args.prepare_home_prefs:
        parser.error(f"--boot-mode {args.boot_mode} cannot be combined with diagnostic --prepare-home-prefs")
    if args.window and not args.display:
        parser.error("--window requires --display")
    if args.boot_touch_test and not args.display:
        parser.error("--boot-touch-test requires --display")
    if args.capture_window_frame and not args.window:
        parser.error("--capture-window-frame requires --window")
    if args.unlimited:
        if not args.window:
            parser.error("--unlimited requires --window")
        if args.timeout_ms is not None or args.instruction_limit is not None:
            parser.error("--unlimited cannot be combined with --timeout-ms or --instruction-limit")
    else:
        if args.timeout_ms is None:
            args.timeout_ms = 120000
        if args.instruction_limit is None:
            args.instruction_limit = 2_000_000_000
    if (not 2 <= args.boot_process_limit <= 224 or
            (not args.unlimited and (args.timeout_ms <= 0 or args.instruction_limit <= 0))):
        parser.error("execution limits must be positive and --boot-process-limit must be 2..224")
    root, host, folder = args.sysroot.resolve(), args.host.resolve(), args.evidence_dir.resolve()
    if folder.is_relative_to(root):
        parser.error("--evidence-dir must be outside the firmware")
    reuse_data = args.boot_mode == "reuse-data"
    data, workers = (args.data_dir.resolve() if reuse_data else folder / "var"), folder / "workers"
    if args.fresh_data_dir:
        data = args.fresh_data_dir.resolve()
        if (data.is_relative_to(root) or data.is_relative_to(folder) or folder.is_relative_to(data)
                or data.exists() or not data.parent.is_dir()):
            parser.error("--fresh-data-dir requires a new sibling or separate location outside firmware and evidence")
    if reuse_data:
        if (not data.is_dir() or data.is_relative_to(root) or root.is_relative_to(data)
                or data.is_relative_to(folder) or folder.is_relative_to(data)):
            parser.error("--data-dir requires an existing directory isolated from firmware and evidence")
    try:
        folder.mkdir(parents=True)
        if not reuse_data:
            data.mkdir()
        workers.mkdir()
    except OSError as error:
        parser.error(str(error))
    command = [host, "--boot", "--sysroot", root, "--system-data", data, "--network", args.network,
               *([] if args.boot_metrics else ["--trace"])]
    if not args.unlimited:
        command.extend(["--timeout-ms", str(args.timeout_ms), "--instruction-limit", str(args.instruction_limit)])
    command.extend(["--boot-process-limit", str(args.boot_process_limit)])
    if args.boot_clock_divisor:
        command.extend(["--boot-clock-divisor", str(divisor)])
    if args.service_profile == "idroid" or args.idle_exit:
        command.append("--idle-exit")
    if args.service_profile == "idroid":
        command.extend(["--service-policy", folder / "idroid-services.tsv"])
    if gpu_mode != "full":
        command.extend(["--gpu-mode", gpu_mode])
    for entry in args.system_env:
        command.extend(["--system-env", entry])
    if args.display:
        command.extend(["--display", args.display])
        if args.window:
            command.append("--window")
        if args.boot_touch_test:
            command.extend(["--boot-touch-test", folder / "touch"])
        elif not args.window or args.capture_window_frame:
            command.extend(["--frame", folder / "panel.bmp"])
    report = {"command": list(map(str, command)), "network": args.network, "runtimeExitCode": None,
              "bootCpuHeadroomRequested": args.boot_cpu_headroom,
              "bootIpcReserveRequested": os.environ.get(
                  "IUWP_BOOT_IPC_RESERVE", "1" if args.boot_process_limit > 64 else "0") == "1",
              "bootMode": args.boot_mode, "evidenceMode": "metrics" if args.boot_metrics else "trace",
              "hostModelLabel": args.host_model, "guestModelLabel": args.guest_model,
              "systemRoot": str(root), "systemData": str(data), "workerTraceDir": str(workers),
              "display": args.display, "window": args.window, "bootProcessLimit": args.boot_process_limit,
              "bootClockDivisor": divisor, "unlimited": args.unlimited,
              "timeoutMs": args.timeout_ms, "instructionLimit": args.instruction_limit,
              "systemEnv": list(args.system_env),
              "serviceProfile": args.service_profile, "gpuMode": gpu_mode, "posterCache": None,
              "servicePolicyEnabled": False, "servicePolicyRemoved": {}, "servicePolicyDeferred": {},
              "servicePolicyActivations": None, "servicePolicyUnresolved": {}, "servicePolicyDemand": {},
              "idleExitRequested": "--idle-exit" in command, "idleExitEnabled": False,
              "idleExitRequests": 0, "idleExitReaps": [], "ignoredServiceOverrides": [],
              "timedOut": False, "disableMissingJobs": args.disable_missing_jobs, "disabledJobs": {},
              "preparedLogDirs": [], "preparedUserDirs": [], "preparedHomePrefs": False,
              "preparedSkipSetup": False, "preparedIdroidHome": False, "skipSetupPrefs": [],
              "ipaQueue": {"present": False, "envId": None, "pendingInstallCount": 0,
                           "pendingUninstallCount": 0, "hasPendingIpa": False},
              "targetImagesVerified": False, "serviceReadiness": "unverified", "firstFrame": "unverified",
              "homeScreen": "unverified", "interaction": "unverified", "phase5A": "unverified",
              "timing": {"clockSource": "monotonic_ns", "prepMs": None, "guestRunMs": None, "verifyMs": None,
                         "totalMs": None, "firstWindowPaintMs": None, "firstInputMs": None,
                         "firstGuestResponseMs": None, "operable": False}}
    if args.boot_touch_test:
        report.update(bootTouchTest=True, bootTouchTestDir=str(folder / "touch"),
                      bootTouchTestLimitation="Headless diagnostics do not verify a window first frame, "
                                              "the home screen, or interaction.")
    try:
        with lock_system_data(data):
            report["launchdUUIDs"] = executable_uuids(root / "sbin/launchd")
            with host.open("rb") as executable:
                report["hostSha256"] = file_digest(executable, "sha256").hexdigest()
            for name, field in (("iuwp_phase3.dll", "bridgeSha256"), ("phase3-sessiond.exe", "sessiondSha256")):
                binary = host.with_name(name)
                if binary.is_file():
                    with binary.open("rb") as stream:
                        report[field] = file_digest(stream, "sha256").hexdigest()
            fresh_idroid = args.service_profile == "idroid" and not reuse_data
            report["preparedLogDirs"], report["preparedUserDirs"] = prepare_initial_directories(
                root, data, logs=args.prepare_log_dirs or fresh_idroid, users=args.prepare_user_dirs or fresh_idroid)
            report["preparedBGRA8"] = False
            if args.prepare_bgra8 or args.prepare_home_prefs:
                destination = data / "Managed Preferences/mobile/.GlobalPreferences.plist"
                destination.parent.mkdir(parents=True, exist_ok=True)
                with destination.open("xb") as stream:
                    plistlib.dump({"CAEnableDeepFramebuffer": False}, stream, fmt=plistlib.FMT_BINARY)
                report["preparedBGRA8"] = True
                if not args.prepare_home_prefs:
                    note = "Diagnostic 8-bit display preference CAEnableDeepFramebuffer=false."
                    report["limitation"] = f"{report['limitation']} {note}" if "limitation" in report else note
            if args.boot_mode == "skip-setup" and args.service_profile == "full":
                report["skipSetupPrefs"] = seed_skip_setup_prefs(root, data)
                report["preparedSkipSetup"] = True
            if args.prepare_home_prefs:
                prefs = _setup_preferences(root, home=True)
                prefs[_SPRINGBOARD_PREFS] = {"SBDontLockEver": True, "SBDisallowGlassTime": True}
                for relative, payload in prefs.items():
                    destination = data / relative
                    destination.parent.mkdir(parents=True, exist_ok=True)
                    destination.write_bytes(plistlib.dumps(payload, fmt=plistlib.FMT_BINARY))
                feature_flags = {
                    "preferences/FeatureFlags/Domain/IconServices.plist": {
                        "EnhancedGlass": {"Enabled": False},
                        "debug_placeholder_icons": {"Enabled": False},
                        "interior_debug_content": {"Enabled": False},
                    }
                }
                for relative, payload in feature_flags.items():
                    destination = data / relative
                    destination.parent.mkdir(parents=True, exist_ok=True)
                    destination.write_bytes(plistlib.dumps(payload, fmt=plistlib.FMT_XML))
                report["preparedHomePrefs"] = True
                note = ("Diagnostic home preferences seeded purplebuddy completion, SBDontLockEver, "
                        "SBDisallowGlassTime, CAEnableDeepFramebuffer=false, and IconServices EnhancedGlass=false.")
                report["limitation"] = f"{report['limitation']} {note}" if "limitation" in report else note
            report["disabledJobs"] = configure_services(root, data, args.service_profile, reuse_data)
            if args.service_profile == "idroid":
                import idroid_services
                report["serviceRegistration"] = {"status": "unobserved"}
                if reuse_data:
                    report["idroidVolumeMode"] = idroid_services.volume_mode(data)
                else:
                    mode = args.boot_mode or "diagnostic-home"
                    report["idroidVolumeMode"] = mode
                    home, persona, staged = prepare_idroid_data(root, data, mode)
                    report["stagedSystemApps"] = staged
                    report["preparedUserDirs"] = sorted(set(report["preparedUserDirs"]) | set(idroid_services.DATA_DIRS))
                    report["preparedPersona"] = persona
                    report["skipSetupPrefs"] = home
                    report["preparedSkipSetup"] = report["preparedIdroidHome"] = bool(home)
                    report["preparedBGRA8"] = True
                try:
                    report["idroidSetupFlags"] = idroid_setup_flags(data)
                except (OSError, ValueError, plistlib.InvalidFileException):
                    if not reuse_data:
                        raise
                    # An unreadable guest preference is not evidence of Setup
                    # completion and must not block a measurement-only boot.
                    report["idroidSetupFlags"] = None
                report["servicePlan"] = idroid_services.compile_plan(root, folder)
                note = ("iDroid iPhone service plan. The signed Apple cache remains intact. "
                        "Only an applied registration report confirms pre-import changes. Excluded from full-service acceptance.")
                if report["idroidVolumeMode"] == "manual":
                    note += " Manual Setup uses reduced services. Use --service-profile full for complete Setup coverage."
                report["limitation"] = f"{report['limitation']} {note}" if "limitation" in report else note
            if args.disable_missing_jobs:
                note = ("Diagnostic subset. Only absent absolute executables in LaunchDaemons "
                        "are disabled in this run's new /var. Job dependencies and timing may change.")
                report["limitation"] = f"{report['limitation']} {note}" if "limitation" in report else note
                report["disabledJobs"] = disable_missing_jobs(root, data)
            ipa_mod = None
            ipa_env_id = None
            ipa_session_id = None
            ipa_env_file = data / "iUWP" / "ipa-queue" / "environment.json"
            if os.path.lexists(ipa_env_file):
                ipa_mod = _load_system_ipa()
                report["ipaQueue"]["present"] = True
                recovery = ipa_mod.recover_queue(data)
                ipa_status = ipa_mod.get_status(data)
                ipa_env_id = ipa_status.get("env_id")
                jobs = ipa_status.get("jobs") or []
                pending_install = sum(1 for job in jobs if job.get("status") == "pending-install")
                pending_uninstall = sum(1 for job in jobs if job.get("status") == "pending-uninstall")
                report["ipaQueue"].update(
                    envId=ipa_env_id,
                    pendingInstallCount=pending_install,
                    pendingUninstallCount=pending_uninstall,
                    hasPendingIpa=(pending_install > 0 or pending_uninstall > 0),
                    recoveredCount=len(recovery.get("recovered") or []),
                )
            try:
                if ipa_mod is not None:
                    started = ipa_mod.begin_session(
                        data, env_id=ipa_env_id, pid=os.getpid(), mode=args.boot_mode or "boot"
                    )
                    ipa_session_id = started["session"]["session_id"]
                    report["ipaQueue"]["sessionStarted"] = True
                    report["ipaQueue"]["sessionId"] = ipa_session_id
                if args.service_profile == "idroid":
                    # Match the panel's explicit override and bridge search.
                    # An actual device failure is only known inside the host.
                    bridge = os.environ.get("WSM_REIMS_DLL") or (args.window and host.with_name("wsm_reims.dll").is_file())
                    cpu = os.environ.get("IUWP_BOOT_CPU_COMPOSITOR") == "1" or bool(args.display and not bridge)
                    report["posterCache"] = poster_cache.refresh(data, gpu_mode, cpu_compositor=cpu)
                guest_start_ns = time.monotonic_ns()
                report["timing"]["prepMs"] = round((guest_start_ns - request_start_ns) / 1_000_000, 3)
                with (folder / "startup.stdout.log").open("wb") as out, (folder / "startup.stderr.log").open("wb") as err:
                    try:
                        # Standalone capture parses the normal Mach trap and audit records.
                        # Detailed service delivery records change the trap line format.
                        env = os.environ.copy()
                        env.pop("IUWP_SUPERVISED", None)
                        env.pop("IUWP_BOOT_IPC_TRACE", None)
                        env.pop("IUWP_BOOT_CPU_HEADROOM", None)
                        if args.boot_cpu_headroom:
                            env["IUWP_BOOT_CPU_HEADROOM"] = "1"
                        env.pop("IUWP_BOOT_METRICS", None)
                        if args.boot_metrics:
                            for key in ("IUWP_PROFILE_GUEST", "IUWP_BOOT_ROUTE_ID", "IUWP_BOOT_ROUTE_FILE"):
                                env.pop(key, None)
                            env.update(IUWP_BOOT_METRICS="1", IUWP_PROFILE_TRANSLATION="1")
                        env["IUWP_BOOT_TRACE_DIR"] = str(workers)
                        timeout = None if args.unlimited else args.timeout_ms / 1000 + 10
                        run = subprocess.run(command, env=env, stdout=out, stderr=err, timeout=timeout)
                        report["runtimeExitCode"] = run.returncode
                    except subprocess.TimeoutExpired as error:
                        report.update(timedOut=True, error=str(error))
                guest_end_ns = time.monotonic_ns()
                end_tick = host_tick()
                report["timing"]["guestRunMs"] = round((guest_end_ns - guest_start_ns) / 1_000_000, 3)
            finally:
                if ipa_mod is not None and ipa_session_id is not None:
                    try:
                        ipa_mod.end_session(data, env_id=ipa_env_id, session_id=ipa_session_id)
                        report["ipaQueue"]["sessionStopped"] = True
                    except (OSError, ValueError, RuntimeError) as stop_error:
                        report["ipaQueue"]["sessionStopError"] = str(stop_error)
                        if "error" not in report:
                            report["error"] = f"failed to stop IPA queue session: {stop_error}"
            # Host-managed touch snapshots are not panel captures or window paints.
            installed = daemon_inventory(root)[0] if args.track_installed_daemons else None
            report.update(inspect_boot(folder, report["launchdUUIDs"], None if args.boot_touch_test else args.display,
                                       installed=installed, data_dir=data, timing=report["timing"],
                                       mode=args.boot_mode, start_tick=request_tick, end_tick=end_tick,
                                       window=args.window,
                                       capture_window=args.capture_window_frame))
            report["exitClassification"] = classify_runtime_exit(report)
            if args.capture_window_frame and report["panelOutput"]["verified"]:
                report["firstFrame"] = "verified"
            report["timing"]["verifyMs"] = round((time.monotonic_ns() - guest_end_ns) / 1_000_000, 3)
    except (OSError, ValueError, RuntimeError, plistlib.InvalidFileException) as error:
        report["error"] = str(error)
    report["timing"]["totalMs"] = round((time.monotonic_ns() - request_start_ns) / 1_000_000, 3)
    output = folder / "phase5a.json"
    output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"Target images verified: {report['targetImagesVerified']}. Home screen and interaction unverified.")
    if args.boot_touch_test:
        print(report["bootTouchTestLimitation"])
    elif args.display and (not args.window or args.capture_window_frame):
        print(f"Panel output verified: {report.get('panelOutput', {}).get('verified', False)}.")
    print(f"Runtime exit code: {report['runtimeExitCode']}. Evidence: {output}")
    if "error" in report:
        print(report["error"], file=sys.stderr)
    return int(not report["targetImagesVerified"] or report["runtimeExitCode"] != 0 or "error" in report)


if __name__ == "__main__":
    sys.exit(main())
