# Phase 5A D1 Audit: Setup → `profiled` (532B) and `tccd` Sandbox Profile Loading

2026-12-28 | Base commit `b6712f1` | Read-only audit against `C:\Users\ben_l\Documents\Coding\iUWP\build\`

## Summary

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

## 3. Host Syscall Handler (`iNT/src/darwin/process.hpp`)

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

## 5. Safe Next Steps (No Policy Weakening)

1. **Confirmed against local 24C69 IPSW (`build\manager-full-ipsw-c4b0b45\iPhone14,7_27.3_24C69_Restore.ipsw`, probed via `iuwp-firmware.exe`)**:
   - `OS` (`141-80802-101.dmg.aea`): `System/Library/Sandbox/Profiles/` contains **only** `com.apple.doorsd.sb`; `usr/share/sandbox` does **not** exist; `TCC.framework/Support/` contains **only** `tccd`.
   - `Cryptex1,AppOS` (`141-82350-110.dmg`) and `Cryptex1,SystemOS` (`141-81792-108.dmg.aea`): contain no `System/Library/Sandbox` or `com.apple.tccd.sb`.
   - Therefore `com.apple.tccd.sb` is **genuinely absent** from the 24C69 Erase IPSW — extracting `.sb` files cannot resolve `tccd`. On 24C69, `tccd` relies on `__mac_syscall("Sandbox", 0x16, ...)` before falling back to those absent paths.
2. **Do NOT** disable RunningBoard/Setup watchdogs, do **NOT** remove `com.apple.tccd.plist`, and do **NOT** fabricate an allow-all stub for `__mac_syscall("Sandbox", 0x16, ...)` or a permissive `com.apple.tccd.sb`.
3. Once a cold boot passes `lsd.mapdb` and reaches Setup → `profiled`, correlate the 532-byte request's reply right across `profiled` worker traces to confirm whether `profiled` is blocked on `tccd`, another daemon, or CPU/scheduling latency.
4. Implement `__mac_syscall("Sandbox", 0x16, ...)` strictly from guest/XNU semantics and enforce real profile/entitlement rules with negative tests.
