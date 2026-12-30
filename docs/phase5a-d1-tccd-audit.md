# Phase 5A D1 Audit: Setup → `profiled` (532B) and `tccd` Sandbox Profile Loading

2026-12-28 | Base commit `b6712f1` | Read-only audit against `C:\Users\ben_l\Documents\Coding\iUWP\build\`

## 2026-12-29 · P0-5 follow-up

Both 720 s traces have 19 Sandbox exits before Setup runs and one more later. In
`build/phase5a-all-181/startup.stderr.log`, lines 274402, 367514 and 447188
record the 19th exit (PID 517), Setup running (713) and the 20th exit (826).
The corresponding lines in run 167 are 285317, 340033 and 430790. All 20 worker
logs in each run end in the same namespace 25 abort. In run 181, the 532-byte
delivery to profiled at `workers/150.stderr.log:7460` carries reply right
`a203`. The receive name `a003` is destroyed after the Setup watchdog fires.
The two earlier handshake timeouts are on a different thread.

### Named profile support

The SHA-384 of the local D27AP `kernelcache.release.iphone14b` matches the
24C69 BuildManifest. Its decompressed profile data contains the name
`com.apple.tccd` at file offset `0xa0abca` and the service's temporary paths
and Library/TCC under `0xa0afb3–0xa0b110`. In the same build's shared cache,
`libsandbox.1.dylib` at `0x2d0e8f23c` passes one name pointer to selector
`0x16`. A successful probe constructs a named profile. At `0x2d0e8f3ac`,
selector 1 takes three 64-bit fields for the name, optional parameters and
their byte count. Selector 0 is a separate bytecode path.

System Mode supports only this signed mobile service on the matching D27AP
trust cache. It requires a launchd service, exact path, CodeDirectory identifier
and hash, UID/GID 501 and a verified true `com.apple.private.security.storage.TCC`
entitlement. Probing leaves permissions unchanged. Applying requires null
parameters and no pre-existing host file handles on the data volume.
The host restricts data files to the TCC database and the service's two
temporary trees, with metadata probes on their ancestors. It also blocks data
file imports, network access through the host network mode, spawn and exec.
The profile uses existing firmware, IPC and VFS checks. It covers a subset of
the built-in policy and does not interpret arbitrary Seatbelt bytecode or
decide TCC authorization requests.

### Guest verification

Local evidence in `build/p05-tcc/boot1/` uses the run 181 bridge and full
724-job root, a fresh volume, manual first boot, network off, 192 process
slots, normal clock, detailed IPC and a 720 s budget. Host SHA-256 starts
with `a4f5bd073263`, bridge with `b48c7b58a668`. Line numbers below are
within the individual worker logs.

| Process | Lines | Observed result |
| --- | --- | --- |
| tccd 36/125 | 1148–1149, 1195, 1232 | Probe and apply both succeed. The guest creates its TCC directory and opens TCC.db. |
| profiled 150/275 | 9102, 9116, 9153–9154 | Looks up com.apple.tccd, sends the 52-byte handshake successfully on the first attempt, sends 176 bytes and waits on local port 3003. |
| tccd 36/125 | 8023, 8030, 8110 | Receives that handshake and the request from 150/275, then sends 44 bytes on translated reply right 11c03. |
| profiled 150/275 | 9443 | Receives 44 bytes from 36/125 on 3003 and resumes thread 2. |

The database and WAL copied after shutdown pass SQLite `quick_check`.
There was one tccd launch and no Sandbox exit. The new
`phase5a.json.launchdSandboxExits` counts launchd notices once per label
and PID independently of image verification and signal exits. Replaying
both original traces gives 20 missing-profile exits each.

Setup could not spawn on this run. At `startup.stderr.log:332552` (718.65 s
relative to the first launchd clock), `child-table-full=191/191` returns
hex errno 23 (EAGAIN). The run hit its budget with no first frame. The
96-byte replies to other clients do not establish a reply to Setup.

### Setup still times out after the TCC exchange

`build/p05-tcc/boot2/` repeats the test with a new volume, a 224-slot
limit and a 1,050 s diagnostic budget. Neither change affects the guest
watchdog. There were zero table-full failures and zero Sandbox exits.
One tccd image (36/101) applied the profile at lines 1180–1181. Its
lines 8158 and 8192 show the 176-byte request from profiled 157/289 and
the 44-byte reply on 10903. In profiled, thread 2 resumes at line 6597.
Separately, chronod 102 receives SpringBoard's 612-byte request at line
20417 and sends 928 bytes at line 20621. SpringBoard 27 receives that
reply and resumes thread 3 at line 53455.

Times use the adjacent 24 MHz clock samples relative to launchd's first
clock. They bound events within a log and do not measure individual calls.

| Seconds | Log and lines | Event |
| --- | --- | --- |
| 945.19 | startup.stderr.log 402802 | Setup PID 790 launches. |
| 956.89–957.49 | workers/790.stderr.log 5141–5142 | Setup sends 532 bytes and waits on 2303. |
| 956.91–956.95 | workers/157.stderr.log 10338 | profiled receives the request from 790/1372 on d103, reply name d303. |
| 966.34 | workers/22.stderr.log 73249 | RunningBoard succeeds in terminating PID 790 with 0x8badf00d. |
| 966.43 | startup.stderr.log 416062 | launchd records SIGKILL. |
| 967.83–967.89 | workers/157.stderr.log 10606 | Receive name d103 is destroyed. |
| ≥969.015 | workers/157.stderr.log 10731 | Local name d303 is deallocated. No send on it was observed. |

Reproduce the last two observations with
`python -B iNT/tests/boot_ipc_waits.py build/p05-tcc/boot2` and inspect
the pending request for PID 790. The two names have separate lifetimes.
Local deallocation alone cannot rule out forwarding or name reuse.
The 962.814–967.831 s interval in profiled includes a temporary
EffectiveUserSettings.plist open, write and fsync as well as scheduling.
It overlaps the watchdog. Finer timing is required before attributing
the delay to any specific operation. Neither run produced a first frame
or verified user input. The TCC exchange succeeded in both runs, so its
previous failure cannot by itself account for the outstanding Setup wait.

## Original audit summary

Every `com.apple.tccd` launch in expanded D27AP 24C69 boots (`phase5a-all-104`, `105`, `106`) passes `xpcproxy` and `setexec`, fails `__mac_syscall("Sandbox", 0x16, ...)` with `ENOSYS` (`errno 4e` / 78), probes two absent `.sb` profile paths that both return `ENOENT` (`errno 2`), and aborts with `OS_REASON_SANDBOX` (`namespace 25, code 0`) `"com.apple.tccd: profile not found"` before checking in.

Separately, in the Round 93 long diagnostic (`docs/phase5-ios.md`), Setup received SpringBoard's 2,380-byte reply and sent a 532-byte request to `profiled` at `1354.716 s`; a different `profiled` worker dequeued it at `1354.756 s`, and no 96-byte reply appeared before RunningBoard terminated Setup at `1381.5 s`. **Evidence does not establish that `tccd` failure alone explains the 532-byte `profiled` hang** — in `phase5a-battery-06`, `com.apple.tccd` was disabled yet Setup still launched (`pid=52`).

## 1. Exact `tccd` Failure Evidence

### Run 106 trace (`build\phase5a-all-106\workers\108.stderr.log`)

| Line | Record |
| ---: | --- |
| 545 | `posix_spawn[244] ... path=/System/Library/PrivateFrameworks/TCC.framework/Support/tccd ... -> 0` |
| 551 | `system-image pid=108 parent=1 uid=501 gid=501 version=190 platform=1 path=/System/Library/PrivateFrameworks/TCC.framework/Support/tccd` |
| 1117 | `pc=23fd89678 __mac_syscall[381] 2d0e8ffee 16 17fffff498 -> errno 4e` (selector `0x16` = 22, `ENOSYS`) |
| 1119 | `pc=23fd89730 open_nocancel[398] 31e7626d0 0 0 path=/System/Library/Sandbox/Profiles/com.apple.tccd.sb -> errno 2` (`ENOENT`) |
| 1121 | `pc=23fd89730 open_nocancel[398] 31e7626d0 0 0 path=/usr/share/sandbox/com.apple.tccd.sb -> errno 2` (`ENOENT`) |
| 1167 | `stop pc=23fd95f44 lr=23fdb87a0 thread=1 sp=17fffff470 fp=17fffff4b0` |
| 1174 | `system child: guest abort (namespace 25, code 0) com.apple.tccd: profile not found` |

The same abort sequence repeats on every `tccd` attempt inspected (`pid=36` lines 1130/1132/1134/1187, `pid=108` lines 1117/1119/1121/1174, `pid=119` lines 1125/1127/1129/1182 in run 106).

### Counts across runs 104–106 and baseline `battery-06`

| Run | `com.apple.tccd` status | `com.apple.tccd: profile not found` logs | `open_nocancel` ENOENT logs | `profiled` lookup for `com.apple.tccd` | Setup attempts |
| --- | --- | ---: | ---: | --- | ---: |
| `phase5a-all-104` | verified, 15 attempts | 15 | 15 | yes (e.g. `workers/102`, `107`, `124`, `125`, `127`, `131`, `139`, `140`, `146`, `149`) | 0 |
| `phase5a-all-105` | verified, 12 attempts | 11 | 11 | present | 0 |
| `phase5a-all-106` | verified, 13 attempts | 13 | 13 | yes (`workers/149.stderr.log:6465,6902`) | 0 |
| `phase5a-battery-06` | **disabled** in `disabledJobs` | 0 | 0 | yes (`workers/39.stderr.log:8574,8632`, `workers/46.stderr.log:9157,9257`) | 1 (`pid=52`) |

Note: `workers/*.stderr.log` wildcard counts of `path=.../tccd` include 1 extra non-`tccd` worker reading the binary (e.g. run 106 `workers/98.stderr.log:13044`, `openat` of `/System/Library/PrivateFrameworks/TCC.framework/Support/tccd`).

## 2. Firmware Root & Path Manifest Inventory

Checked read-only against `C:\Users\ben_l\Documents\Coding\iUWP\build\full5a-bundles-24C69`, `build\full5a-profiles`, and all `*24C69*` directories under `build\`:

- **`iNT/tools/firmware/phase5a.paths`**: **0** entries matching `sandbox`, `tcc`, or `.sb`.
- **`iNT/tools/firmware/phase5a_services.py` (line 21)**: `SERVICE_TREES` includes `"Sandbox/Profiles"` (relative to `System/Library/`), and does **not** include `usr/share/sandbox`.
- **`build\full5a-bundles-24C69\System\Library\Sandbox\Profiles\`**: exists, contains **only one file**:
  - `com.apple.doorsd.sb` (5,011 bytes)
  - `com.apple.tccd.sb` is **absent**.
- **`build\full5a-bundles-24C69\usr\share\sandbox`**: directory **does not exist**.
- **Other `.sb` files in `build\full5a-bundles-24C69`**:
  - `System\Library\CoreServices\XPCServices\ReportCrashService.xpc\com.apple.ReportCrashService.sb`
  - `System\Library\PrivateFrameworks\IconServices.framework\framework.sb`
  - `System\Library\PrivateFrameworks\RunningBoardServices.framework\framework.sb`
  - `System\Library\Sandbox\Profiles\com.apple.doorsd.sb`
  - (Note: `System\Library\PrivateFrameworks\CloudServices.framework\Helpers\com.apple.sbd` is a helper executable, not a sandbox profile.)
- **`build\full5a-profiles\System\Library\Sandbox\Profiles\`**: also contains only `com.apple.doorsd.sb`.
- **All other `*24C69*` roots under `build\`**: **0** contain `System\Library\Sandbox\Profiles\com.apple.tccd.sb` or `usr\share\sandbox\com.apple.tccd.sb`.
- **`TCC.framework` contents**: `Info.plist`, `Support\tccd`, `_CodeSignature\CodeResources` (no `.sb` profile inside the framework bundle).
- **`com.apple.tccd.plist`**: launches `/System/Library/PrivateFrameworks/TCC.framework/Support/tccd` as `UserName=mobile`, `POSIXSpawnType=Adaptive`, `EnablePressuredExit=true`, `ThrottleInterval=1`.

## 3. Original host syscall handler (`iNT/src/darwin/process.hpp` at `b6712f1`)

- Line 4851 dispatches `B___mac_syscall` to `queryPolicy(const Args& a)` (line 685).
- For `"AMFI"`, only selectors `0x66` and `90` are handled.
- For `"Sandbox"`, only selectors `0x43`, `4`, `12`, and `2` are accepted (line 710).
- Selector **`0x16` (22)** is rejected with **`ENOSYS_` (`errno 4e`)** before `tccd` falls back to probing the two filesystem `.sb` paths.

## 4. Setup → `profiled` (532B Request, Round 93)

From `docs/phase5-ios.md` ("Expanded D27AP evidence through run 97"):
- `profiled 135` looked up `com.apple.tccd` around 195 s; its 52-byte handshake on local listener `7103` timed out twice.
- All 19 `tccd` launches passed `setexec` and aborted with `profile not found`.
- Setup received its SpringBoard reply, then sent a 532-byte request to `profiled` at `1354.716 s`.
- A different `profiled` worker dequeued it at `1354.756 s`.
- No expected 96-byte reply was observed before RunningBoard terminated Setup at `1381.5 s`.
- In runs 104–106 (240 s budget), SpringBoard never received the `lsd.mapdb` reply, so Setup never launched in those runs.

## 5. Original audit recommendations

1. **Confirmed against local 24C69 IPSW (`build\manager-full-ipsw-c4b0b45\iPhone14,7_27.3_24C69_Restore.ipsw`, probed via `iuwp-firmware.exe`)**:
   - `OS` (`141-80802-101.dmg.aea`): `System/Library/Sandbox/Profiles/` contains **only** `com.apple.doorsd.sb`; `usr/share/sandbox` does **not** exist; `TCC.framework/Support/` contains **only** `tccd`.
   - `Cryptex1,AppOS` (`141-82350-110.dmg`) and `Cryptex1,SystemOS` (`141-81792-108.dmg.aea`): contain no `System/Library/Sandbox` or `com.apple.tccd.sb`.
   - Therefore `com.apple.tccd.sb` is **genuinely absent** from the 24C69 Erase IPSW — extracting `.sb` files cannot resolve `tccd`. On 24C69, `tccd` relies on `__mac_syscall("Sandbox", 0x16, ...)` before falling back to those absent paths.
2. **Do NOT** disable RunningBoard/Setup watchdogs, do **NOT** remove `com.apple.tccd.plist`, and do **NOT** fabricate an allow-all stub for `__mac_syscall("Sandbox", 0x16, ...)` or a permissive `com.apple.tccd.sb`.
3. Once a cold boot passes `lsd.mapdb` and reaches Setup → `profiled`, correlate the 532-byte request's reply right across `profiled` worker traces to confirm whether `profiled` is blocked on `tccd`, another daemon, or CPU/scheduling latency.
4. Implement `__mac_syscall("Sandbox", 0x16, ...)` strictly from guest/XNU semantics and enforce real profile/entitlement rules with negative tests.
