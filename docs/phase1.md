# Phase 1 firmware and data environments

The [Phase 1 plan](phases.md) covers preparing a system, validating its shared caches and selecting writable data for the same application across launches. WSApple delegates guest execution to [iNT](../iNT/README.md) or [WSM](../wsm/README.md).

## Prepare and verify

Use PowerShell 7 with Rust for Windows MSVC and the C++ build tools. From the repository root, substitute an existing iNT sysroot, a WSM runtime directory containing `manifest.json`, or a trusted local IPSW for the input path. Use a new output directory outside that input.

```powershell
cargo build --locked --release
$tool = (Resolve-Path .\target\release\wsapple.exe).Path
$workspace = Join-Path $PWD '.local\ios'
& $tool prepare --source .\iNT\.cache\sysroot --out $workspace
& $tool verify --workspace $workspace
```

An existing system is registered in place. An IPSW is identified by `BuildManifest.plist` and extracted into a staging directory. WSApple checks the platform, version and build before publishing the workspace. Failed preparation leaves the destination free for a retry.

- For iOS IPSWs, build the [iNT extractor](../iNT/tools/build-firmware.ps1) or supply `--extractor <path-to-iuwp-firmware.exe>`. The default path is `iNT/build/iuwp-firmware.exe` in the build checkout.
- For macOS IPSWs, WSApple calls [wsm-fwprep](../wsm/crates/wsm-fwprep/src/lib.rs) directly. Its default board is `j313ap`. Pass `--board <device-class>` to select an IPSW identity. Encrypted images may require network access to Apple's public firmware metadata. WSM can cache a sidecar next to the IPSW.

Both commands emit the inventory as JSON. The saved `workspace.json` records the runtime, system root, version, build, cache paths, UUIDs, sizes, SHA-256 digests and writable locations. Keep the workspace and registered source at their recorded locations. Windows junctions and symbolic links are rejected on checked paths. The guest hosts enforce read-only system mounts. Windows file permissions stay unchanged.

## Run with a data environment

Build the native host separately. For iOS, supply the bundle identifier and a Windows path to the guest executable. The following example uses the sysroot probe built by `iNT/build.ps1 -Test`.

```powershell
$iosHost = (Resolve-Path .\iNT\build\iuwp.exe).Path
$guest = (Resolve-Path .\iNT\build\sysroot).Path
& $tool run --workspace $workspace --host $iosHost --app org.wsapple.probe --isolated work --show-paths -- $guest
```

For macOS, supply a guest path after `--`. This example requires a prepared runtime and a WSM host.

```powershell
$mac = Join-Path $PWD '.local\mac'
& $tool prepare --source .\wsm\runtime-out --out $mac
& $tool run --workspace $mac --host .\wsm\target\release\wsm.exe --temporary --show-paths -- /bin/echo hello
```

Every launch rediscovers and hashes the cache set before allocating data or starting the host. A failure names the affected file. Full verification can take several seconds for a multi-gigabyte cache set. `--show-paths` writes session JSON to stderr. Guest output and the host exit code pass through.

| Selection | Writable path under the workspace | Marker written | Reopened from another working directory |
| --- | --- | --- | --- |
| Default | `environments/default/Data` | A | A |
| `--isolated work` | `environments/isolated/<key(work)>/Data` | B | B |
| `--temporary` | `environments/temporary/session-<random>/Data` | C | Empty |

`key` is the lowercase hexadecimal SHA-256 of the exact UTF-8 name. iOS uses `<Data>/<key(bundle-id)>/data` for `--home` and launches with networking off. Its [container layout](../iNT/tools/container.paths) is shared with the iNT installer. macOS receives `WSM_DATA_DIR` on the host process. Each new volume is initialized once and leaves the original WSM runtime's `Data` untouched.

Temporary sessions use independent directories. The launcher cleans its own directory on host exit, including a nonzero exit, or on a failed launch. Forcibly terminating the launcher itself can leave an unused directory behind. Later launches always allocate fresh temporary paths.

## Reproduce the checks

The first command needs Python 3 and the Rust build environment. It generates the fixtures locally and requires no Apple images. The second adds real iOS checks with the iNT test build. Use `-RustBin <directory>` if Cargo is outside PATH.

```powershell
./test.ps1 -Suite Phase1
./test.ps1 -Suite Phase1 -IosSysroot .\iNT\.cache\sysroot -IosBuild .\iNT\build
```

### Results on 2026-12-20

The host was Windows 11 Pro x64 build 26300 with PowerShell 7.7, Rust 1.100.1 MSVC and Python 3.14. The suite passed 13 WSApple unit tests, both [CLI scenarios](../integration/phase1.rs), 15 wsm-fwprep tests and 25 iNT launcher tests. WSM's ignored `inspect_cryptex_fext` requires an external restore image and sidecar.

| Input | Coverage and result |
| --- | --- |
| Synthetic iOS 17.1 (21B74) | The iNT extractor protocol ran with a test double. A build mismatch rolled back preparation. A prepared sysroot passed the marker checks. |
| Synthetic macOS 15.3 (24D60, j313ap) | WSM extracted a generated IPSW, verified its runtime and mapped `/Users/wsm/Documents/probe.txt` through its real GuestVfs. The marker checks passed. Neither `/usr/lib/dyld` nor a sibling had a writable overlay. The loader bytes stayed unchanged. |
| Real iOS 27.3 (24C69) sysroot | The [Foundation probe](../integration/ios_data.py) ran `org.wsapple.defaults` through an existing iNT build with networking off. All nine calls printed `defaults ok` and exited 0. Reopening returned A, B and an empty domain. The [guest sysroot probe](../iNT/tests/guest/sysroot.c) printed `dyld_v1`, observed `EROFS` on a write-open of `/usr/lib/dyld` and exited 0. |

Both synthetic sets used main UUID `11111111-1111-1111-1111-111111111111` and member UUID `22222222-2222-2222-2222-222222222222`. Both rejected a missing member and a content change preserving length and UUID before launching the host. Both propagated exit code 37 and removed the failed temporary session.

The real iOS inventory contained 87 files totaling 6,423,150,592 bytes. Its main cache UUID was `99834770-A62C-3B37-8AA4-E418CDD0ED4B` with SHA-256 `d6654bde76572cb880023627daeea1aef713990aacd5854372eebe2623d0c6ec`. The loader SHA-256 remained `450420ec6ca567a0561de7afe8c31074e05e8497e0803d977c0d27f9187376f3`. The existing iNT host had SHA-256 `7ca090eb554d0aaf929ed9a0a99a3e5afe9f1acdbae79ec4e17f06579705481a`.

### Pending verification

- A complete iOS IPSW is still needed for end-to-end extraction. The local partial image identified as 27.3 (24C69, d27ap) failed segment authentication during UIKit extraction. No workspace was published.
- Real macOS preparation, the same application checks under a native WSM host and guest syscall-level write denial remain pending until a complete IPSW or prepared runtime is available.
- Windows 10 22H2 and Windows on ARM64 remain untested. The separate Phase 0 execution baseline is outside these results.
