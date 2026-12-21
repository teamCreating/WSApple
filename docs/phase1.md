# Phase 1 firmware and data environments

The [Phase 1 plan](phases.md) covers preparing a system, validating its shared caches and selecting writable data for the same application across launches. WSApple delegates guest execution to [iNT](../iNT/README.md) or [WSM](../wsm/README.md).

## Prepare and verify

Use PowerShell 7.3 or later with Rust for Windows MSVC and the C++ build tools. From the repository root, substitute an existing iNT sysroot, a WSM runtime directory containing `manifest.json`, or a trusted local IPSW for the input path. Use a new output directory outside that input. The commands below use the [default Cargo target directory](../.cargo/config.toml). If you set `CARGO_TARGET_DIR`, adjust the executable paths accordingly.

```powershell
cargo build --locked --release -p wsapple
$tool = (Resolve-Path .\wsm\target\release\wsapple.exe).Path
$workspace = Join-Path $PWD '.local\ios'
& $tool prepare --source .\iNT\.cache\sysroot --out $workspace
& $tool verify --workspace $workspace
```

An existing system is registered in place. An IPSW is identified by `BuildManifest.plist` and extracted into a staging directory. WSApple checks the platform, version and build before publishing the workspace. Failed preparation leaves the destination free for a retry.

`wsapple prepare` extracts a full macOS runtime from an IPSW. You can also register a [Phase 2 command-line subset](phase2.md) created with `wsm-fwprep install --phase2-cli`. Its inventory contains `firmware.phase2_cli = true`. Reopening a workspace checks this flag to catch a change in scope. Existing inventories without the flag still describe full installations. Use a full macOS runtime for system boot.

- For iOS IPSWs, build the [iNT extractor](../iNT/tools/build-firmware.ps1) or supply `--extractor <path-to-iuwp-firmware.exe>`. The default path is `iNT/build/iuwp-firmware.exe` in the build checkout. The current extractor includes UIKit, [HTTPS trust resources](../iNT/tools/firmware/trust.paths), [boot](../iNT/tools/firmware/boot.paths) and [Home screen](../iNT/tools/firmware/home.paths) resources and the device's static trust cache. See [window networking](phase5b-ios.md#window-networking) to update an existing app sysroot for HTTPS. For a [Phase 4 boot](phase4.md), prepare a fresh workspace if your existing sysroot contains only the original app-mode resources.
- For macOS IPSWs, WSApple calls [wsm-fwprep](../wsm/crates/wsm-fwprep/src/lib.rs) directly. Its default board is `j313ap`. Pass `--board <device-class>` to select an IPSW identity. Encrypted images may require network access to Apple's public firmware metadata. WSM can cache a sidecar next to the IPSW.

Both commands emit the inventory as JSON. The saved `workspace.json` records the runtime, system root, version, build, cache paths, UUIDs, sizes, SHA-256 digests and writable locations. Keep the workspace and registered source at their recorded locations. Windows junctions and symbolic links are rejected on checked paths. The guest hosts enforce read-only system mounts. Windows file permissions stay unchanged.

## Run with a data environment

Build the native host separately. For iOS, supply the bundle identifier and a Windows path to the guest executable. The following example uses the sysroot probe built by `iNT/build.ps1 -Test`.

```powershell
$iosHost = (Resolve-Path .\iNT\build\iuwp.exe).Path
$guest = (Resolve-Path .\iNT\build\sysroot).Path
& $tool run --workspace $workspace --host $iosHost --app org.wsapple.probe --isolated work --show-paths -- $guest
```

For macOS, supply a guest path after `--`. This example requires a prepared runtime and a WSM host with dynamic arm64e support. The Phase 1 guest test below uses a static executable.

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

Run `./test.ps1 -Suite Phase1` with Python 3 and Rust to check generated fixtures without Apple images. For the two real systems below, use x64 Developer PowerShell 7 with MSVC, CMake, Ninja, Rust and uv. If Cargo is outside PATH, supply `-RustBin <directory>` to the test script.

### Build the hosts and extract the two restore images

The [WSM dependency script](../tools/prepare-wsm.ps1) and the regular WSM build both use the [shared source lock](../tools/wsm/sources.lock) and [Windows x64 adaptations](../tools/wsm/dynarmic.ps1). A prepared dependency tree can be reused with a matching lock. The iNT test build provides the host, probe executables and Zig 0.14.1.

```powershell
./iNT/build.ps1 -Test
./iNT/tools/build-firmware.ps1
./tools/prepare-wsm.ps1
cargo build --locked --release -p wsm -p wsm-fwprep -p wsapple --bins
```

The downloads total 37.6 GB. The fetcher resolves the specified builds through ipsw.me and downloads them from Apple. Check both digest confirmations before preparing each workspace. A preallocated file can have the final size while still incomplete. Use new output paths for a fresh extraction.

```powershell
$images = '.local/firmware'
pwsh -NoProfile -File ./wsm/scripts/fetch-ipsw.ps1 -Device 'iPhone14,7' -Build 24C69 -OutDir $images
pwsh -NoProfile -File ./wsm/scripts/fetch-ipsw.ps1 -Device 'MacBookAir10,1' -Build 26C62 -OutDir $images
./wsm/target/release/wsapple.exe prepare --source "$images/iPhone14,7_27.3_24C69_Restore.ipsw" --board d27ap --out .local/ios-24C69
./wsm/target/release/wsapple.exe prepare --source "$images/UniversalMac_27.3_26C62_Restore.ipsw" --board j313ap --out .local/mac-26C62
```

### Recheck existing workspaces

The guest tests register the two extracted systems in disposable workspaces. The saved default volumes are left clean. Either guest check can be selected separately. Use `-IosBuild`, `-MacHost` or `-ZigPath` to override the default build locations.

```powershell
./wsm/target/release/wsapple.exe verify --workspace .local/ios-24C69
./wsm/target/release/wsapple.exe verify --workspace .local/mac-26C62
./wsm/target/release/wsm-fwprep.exe verify --dir .local/mac-26C62/firmware
./test.ps1 -Suite Phase1 -IosSysroot .local/ios-24C69/firmware -MacRuntime .local/mac-26C62/firmware
```

### Recorded Phase 1 results on 2026-12-20

**Both real IPSW extractions and guest data checks passed** on Windows 11 Pro x64 build 26300 with PowerShell 7.7, Rust 1.100.1 MSVC and Python 3.14. WSApple used the Phase 1 preparer from `f1ffc04` and the WSM host build from `7a86e84`. Both images matched the catalog's SHA-256 and SHA-1. The product, board and build were checked in `BuildManifest.plist`. Each extracted `SystemVersion.plist` matched the expected version and build. The saved inventories matched `verify` before and after testing.

| 27.3 restore image | Bytes | IPSW SHA-256 |
| --- | ---: | --- |
| iPhone14,7 · 24C69 · d27ap | 11,638,570,565 | `a847a17a4acb3d44819581c376b27cbcdd4f6af8f6bb6d3eac3166145c08c048` |
| UniversalMac · 26C62 · j313ap | 25,967,679,363 | `4a7db30fe135832b8955753c21722894324640f6cf772a5cb7522cda31d9cb87` |

| Inventory including main cache | iOS | macOS |
| --- | --- | --- |
| Cache files | 87 | 82 |
| Cache bytes | 6,423,150,592 | 7,228,473,344 |
| Main UUID | `99834770-A62C-3B37-8AA4-E418CDD0ED4B` | `E5C038AD-820A-3CD0-B4AC-962803B1EDB0` |
| Main SHA-256 | `d6654bde76572cb880023627daeea1aef713990aacd5854372eebe2623d0c6ec` | `d1a57d0b9bc7bf738c28a0429c71361fbb3829c111026daab3e042435e6b111d` |
| Unchanged loader SHA-256 | `450420ec6ca567a0561de7afe8c31074e05e8497e0803d977c0d27f9187376f3` | `342c96ea9563c51b6bfbdc78f04a4e25552c7a6fb6b5408bbf8e4e4c4b2efde3` |

**iOS.** The iNT app-mode extraction produced 152 files, including all 23 [resource paths](../iNT/tools/firmware/uikit.paths) and `libobjc-trampolines.dylib`. The [Foundation probe](../integration/ios_data.py) ran `org.wsapple.defaults` with networking off under iNT and Unicorn. All nine invocations printed `defaults ok` and exited 0. The [sysroot probe](../iNT/tests/guest/sysroot.c) printed `dyld_v1`, observed `EROFS` on a write-open of `/usr/lib/dyld` and exited 0. The separate [TapLamp check](../iNT/tests/firmware.py) passed the off and on frame, text and input assertions using the existing test IPA and UIKit bridge.

**macOS.** WSM verified 542,284 filesystem entries, 355 registry nodes, 18,577 static trust cache entries, the initial Data volume and zero instruction patches. A separate pass matched the types and sizes of 332,842 files (38,276,758,472 bytes), checked 191,970 directories and found 17,472 symlinks with recorded targets. This checks file lengths and metadata. Per-file content hashes cover the cache inventory.

The [macOS test](../integration/mac_data.rs) installed the same [static ARM64 Mach-O](../integration/mac_data.c) in each selected volume at `/private/tmp/mac_data` before calling the WSApple session launcher. All six WSM runs exited 0. The guest checked the mapped `dyld_v1` header, read the system loader, observed `EROFS` on write-open and checked its marker under `/Users/wsm/Documents`. Both platforms wrote A, B and C, then read A, B and no marker after changing the host working directory. Temporary volumes were removed.

**Cache rejection.** Disposable copies of both real cache sets were tested with `dyld_shared_cache_arm64e.01` removed, then with the last byte changed while preserving the UUID and size. In each case `wsapple run --temporary` exited 1 and named the file before allocating a session or starting the host. Restoring the file returned both copies to their original inventories.

### Synthetic regressions

The original Phase 1 suite also passed 13 WSApple unit tests, both [CLI scenarios](../integration/phase1.rs), 15 wsm-fwprep tests and 25 iNT launcher tests.

| Input | Coverage and result |
| --- | --- |
| Synthetic iOS 17.1 (21B74) | The iNT extractor protocol ran with a test double. A build mismatch rolled back preparation. A prepared sysroot passed the marker checks. |
| Synthetic macOS 15.3 (24D60, j313ap) | WSM extracted a generated IPSW, verified its runtime and mapped `/Users/wsm/Documents/probe.txt` through its real GuestVfs. The marker checks passed. Neither `/usr/lib/dyld` nor a sibling had a writable overlay. The loader bytes stayed unchanged. |

Both synthetic sets used main UUID `11111111-1111-1111-1111-111111111111` and member UUID `22222222-2222-2222-2222-222222222222`. Both rejected a missing member and a content change preserving length and UUID before launching the host. Both propagated exit code 37 and removed the failed temporary session.

### Scope and remaining checks

- The macOS probe uses a static entry point and exercises the mapped cache and guest file syscalls. The original [Dynarmic regression](../wsm/tests/vm_and_dynarmic.rs) stopped at `XPACI` with `UndefinedInsn` at `0x100040008`. Seven of eight VM tests and all three loader tests passed in that run. See [Phase 2](phase2.md) for subsequent dynamic macOS command and CPU execution results. The [Phase 4 rerun](phase4.md) passed the instruction regression and ran `echo`, `pwd` and `ls` through the original macOS dyld.
- The ignored upstream `inspect_cryptex_fext` diagnostic assumes a developer-specific path and block layout and was skipped.
- This Phase 1 report covers Windows 11 x64. The [Phase 0 execution baseline](phase0/README.md) documents separate checks on Windows 10 22H2 and Windows ARM64 cross-linking.
