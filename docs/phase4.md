# Phase 4 system sessions and on-demand services

The [Phase 4 acceptance checks](phases.md) passed on Windows 11 Pro x64 build 26300 with iOS 27.3 (24C69, d27ap) and macOS 27.3 (26C62, j313ap). Each platform boots its own firmware. One coordinator per system session holds the data volume, admits applications and retires their process trees on shutdown.

## Reproduce the checks

Use x64 Developer PowerShell 7.3 or later with MSVC, CMake, Ninja, Git, Rust MSVC and Python 3.11 or later. The iNT build also uses uv. The recorded run used PowerShell 7.7, Rust 1.100.1, Python 3.14.5 and Zig 0.14.1. Run from the checkout root. Prepare the [WSM dependencies](../tools/prepare-wsm.ps1) once before building. The firmware-free run reports both live checks as pending.

```powershell
./tools/prepare-wsm.ps1
./test.ps1 -Suite Phase4
```

For the live tests, follow [the host build and restore image instructions](phase1.md#build-the-hosts-and-extract-the-two-restore-images). Rebuild the x64 iNT host and its matching bridge together. A previous UIKit-only extraction lacks boot files. Extract into a new workspace using the updated WSApple CLI. The iOS preparer combines the UIKit, [boot](../iNT/tools/firmware/boot.paths) and Home resources and extracts the board's static trust cache. A directory registered in place receives no extra files.

```powershell
./iNT/build.ps1 -Test
./iNT/tools/build-firmware.ps1
pwsh -NoProfile -File ./iNT/tools/wsm/phase3/build.ps1 -RuntimeOnly -OutputDirectory ./iNT/build
cargo build --locked --release -p wsapple
$tool = './wsm/target/release/wsapple.exe'
& $tool prepare --source '.local/firmware/iPhone14,7_27.3_24C69_Restore.ipsw' --board d27ap --out .local/ios-boot
& $tool prepare --source .local/firmware/UniversalMac_27.3_26C62_Restore.ipsw --board j313ap --out .local/mac-boot
./test.ps1 -Suite Phase4 -IosSysroot .local/ios-boot/firmware -MacRuntime .local/mac-boot/firmware -Evidence .local/phase4
```

Each firmware argument enables that platform independently. Reuse an existing boot-capable system by passing its directory directly to the suite. The suite builds the WSM binaries for macOS and uses `iNT/build/iuwp.exe` with `iuwp_phase3.dll` for iOS. Override the paths with `-IosBuild`, `-MacHost`, `-ZigPath` or `-RustBin`. The [guest build](../integration/build-session-guest.ps1) uses Zig's Clang and either `ld64.lld` or Rust's bundled `rust-lld`. The [link stub](../integration/session_guest.tbd) declares symbols provided by the guest system.

[The integration test](../integration/phase4.py) registers each prepared source in a disposable workspace and initializes fresh Data. With `-Evidence`, each run saves its own `events.jsonl`, catalog, diagnostics and traces. Paths in a generated catalog can refer to temporary executables. Logs may contain guest data. Keep these directories private. To recheck the iOS system exchange after the workers have exited, substitute the actual run directory below.

```powershell
$run = Get-ChildItem .local/phase4 -Directory -Filter 'ios-*' | Sort-Object LastWriteTime -Descending | Select-Object -First 1
python -B iNT/tests/userspace.py .local/ios-boot/firmware --service-trace "$($run.FullName)/trace"
```

## Use a session

The following macOS example admits the preferences daemon when `settings` first opens. The daemon can remain idle until a guest sends its first request. Use a fresh trace path for each run.

```powershell
$catalog = '.local/session.json'
@'
{
  "apps": {
    "hello": {"program": "/bin/echo", "args": ["hello"]},
    "settings": {
      "program": "/usr/bin/defaults",
      "args": ["write", "org.example.session", "greeting", "-string", "hello"],
      "jobs": ["com.apple.cfprefsd.xpc.daemon"]
    }
  }
}
'@ | Set-Content -LiteralPath $catalog -Encoding utf8NoBOM
$trace = ".local/session-$([guid]::NewGuid())"
@(
  '{"op":"open","name":"hello"}'
  '{"op":"wait","name":"hello"}'
  '{"op":"open","name":"settings"}'
  '{"op":"wait","name":"settings","timeout_ms":45000}'
  '{"op":"status"}'
  '{"op":"shutdown"}'
) | & $tool session --workspace .local/mac-boot --host ./wsm/target/release/wsm.exe --catalog $catalog --temporary --trace-dir $trace
Get-Content "$trace/hello.out"
```

The [coordinator](../session/system/mod.rs) verifies the workspace, selects the default, `--isolated <name>` or `--temporary` volume and acquires the system-session lock. Use a trusted host and [catalog](../session/system/catalog.rs). The CLI accepts one JSON request per line on stdin. The first stdout line is a `boot` event. A boot failure exits with diagnostics on stderr. Other requests get one reply each, except `shutdown` or EOF which terminate the session.

| Request | Reply and behavior |
| --- | --- |
| `status` | Reports the host PID of the launchd worker, Data path, live applications, service map and macOS job labels previously confirmed by the coordinator. |
| `open` with `name` | Returns `opened` and the Windows worker PID. A running application reuses its PID. Startup failures return `error` and leave unrelated workers running. |
| `wait` with `name` | Returns `exit` and the host exit code. `timeout_ms` defaults to 30000. A wait timeout leaves the app running. |
| `shutdown` or EOF | Stops supervised trees, releases the volume lock and discards temporary data. Guest OS shutdown and logout have separate semantics. |

- `apps` maps application IDs to `program` with optional `args`, `requires` and macOS `jobs`. The optional `services` map names workers with `program`, optional `args` and optional `timeout_ms`. Use guest paths for macOS and Windows executable paths to the guest Mach-O files for iOS. Relative host paths resolve from the CLI working directory.
- A `null` service PID means the name is available for demand. The worker must write `READY` followed by a newline to stdout after setting up its endpoint. The coordinator admits the dependent app only after all required workers are ready. Each worker tree has a separate [Windows Job](../session/system/worker.rs). `--trace-dir` preserves logs outside firmware and Data, including app stdout and per-worker errors.
- On macOS, `wsm-sessiond --core` waits for PID 1's published bootstrap right and the three core child images. Observing the kernel directly keeps task allocation in guest order. For each requested job, the coordinator checks `launchctl print`, loads a missing system plist with `bootstrap` and confirms registration. Use `launchctl print` to inspect current job activity.
- On iOS, supply `--host ./iNT/build/iuwp.exe`. The live test uses `--display 390x844@2 --process-limit 42` with networking off. PID 1 creates the first Mach task. Its [bridge](../core/ipc/src/session/managed.rs) returns separate listener and per-app grants over private startup pipes. System children inherit their own bootstrap rights. The `boot` reply permits app admission while system startup continues. The bridge supports up to 16 application services and 32 clients. Names under `com.apple` are reserved for the system. Each client can look up only its declared application services, including an empty grant set.

## Recorded acceptance run on 2026-12-21

The PIDs and values below identify one run. The assertions obtain them from the processes and logs at runtime.

| Observation | iOS 24C69 | macOS 26C62 |
| --- | --- | --- |
| Boot | launchd guest PID 1, task 100, Windows PID 39832 | launchd guest PID 1, Windows PID 24652 |
| System exchange | SpringBoard PID 15, task 121 received MIG 1123 from notifyd PID 120, task 226 for request 1023 | xpcproxy became configd 121, opendirectoryd 122 and notifyd 123. notifyutil read 1813728329 and received the posted name |
| Late service | Original listener 58164, extra listener 7972, both Windows PIDs | cfprefsd guest PID 133 triggered by Mach IPC. The added application service used Windows PID 24192 |
| Live editor | Guest and host PID 55652, Mach name 4867, task 104 | Guest PID 124, host PID 34344, notification token 2 |
| Before and after each failed dependency | `Draft 171bf96b 中文` at undo depth 2 | `Draft 9787c1a3 中文` at undo depth 2 |
| Timeout and fault | Worker 36928 timed out, guest breakpoint in worker 54756 exited 125 | Worker 44768 timed out, guest breakpoint in worker 25948 exited 1 |

**iOS.** The [three-process trace check](../iNT/tests/userspace.py) verifies launchd identity, early tasks, signed configuration loading and the mobile user domain. SpringBoard asked PID 1 for `com.apple.system.notification_center`. The trace follows authorization, the transferred send and receive rights, the reply right translated between tasks and the returned message through to a read-only notification mapping. The editor looked up its original listener once and completed 16 exchanges with the same instance. Two clients shared the extra listener. A third client attached with no grants and failed lookup with guest exit 4.

**macOS.** The initial system table omitted `com.apple.cfprefsd.xpc.daemon`. After registration it showed zero runs. A `defaults write` activated it through Mach IPC. A second `defaults` process and the on-disk plist both returned `1813728329`. A separate [firmware regression](../wsm/tests/phase4_firmware.rs) read `org.wsm.phase4 4198461`, received the notification and found PID 1 and all three original core PIDs still alive 25 seconds later. The dynamic `echo`, `pwd` and `ls` checks passed.

**Application continuity.** The [ARM64 editor](../integration/session_guest.c) holds the UTF-8 text, undo positions and original connection in guest memory. It deletes each input command before applying it. Every edit or state check performs another IPC round trip using the original handle. The test reopens the app, starts a second service, uses it twice, then starts a stalled dependency and one executing `BRK` (`0xd4200020`). Neither failed dependency launches its client. Both editors undo the suffix, append it again, finally undo to empty and exit zero. The test holds Windows process handles across shutdown to verify the boot worker, editor and successful service workers exited.

**Scope.** WSM adapts arm64e instructions at JIT fetch using its canonical address ABI. Guest code bytes remain intact. Hardware pointer authentication is outside this compatibility model. The iNT bridge and the macOS session daemon both use the [shared IPC crate](../core/ipc/Cargo.toml).

## Integration check with the shared IPC crate

On 2026-12-21 the merged Windows x64 build repeated both live checks. SpringBoard (guest PID 15) received reply 1123 from notifyd (guest PID 87) for request 1023. The iOS editor completed 16 exchanges. The macOS notification state, independent preferences read and saved plist agreed on `734887267`. Both editors kept their original connections and undo history through a stalled dependency and a guest breakpoint.

The macOS boot sequence clears `/private/tmp`. The test installs its temporary executable there after the coordinator reports that the core services are ready.

This run covers command-line sessions and controlled applications. The iOS boot log reports unsupported Jetsam high-watermark and system event calls. The macOS core profile omits services such as network and power management. These diagnostics did not prevent the measured exchanges. Interactive login, the iOS Home screen, window handoff, clean guest OS shutdown, Windows 10 22H2 and Windows ARM64 remain unverified here.
