# Phase 5B · iOS applications on Windows

Open a Windows shortcut to launch an installed iOS app. Open it again to restore the same window, including an open edit sheet. The automated [iOS acceptance checks](phases.md) passed on Windows 11 x64 with iOS 27.3 (24C69). Interactive taskbar and physical IME checks are still pending.

## Build and install

Use Developer PowerShell 7 with the MSVC build tools, Rust, Git, uv and Python 3.13 or newer with Pillow. The iNT test build prepares its own Python environment. Keep the checkout in place because the WSApple binaries use its [IPA launcher](../iNT/tools/ipa.py) and guest runtime. From the repository root, build both the native Windows host and the matching UIKit bridge.

```powershell
./iNT/build.ps1 -Test
cargo build --locked --release -p wsapple
```

Follow [Phase 1](phase1.md#build-the-hosts-and-extract-the-two-restore-images) to prepare an iOS workspace with the UIKit resources. The commands below use the extracted workspace directly. Use a trusted, unencrypted ARM64 IPA. The two example downloads are [Calculator 1.1.1 (3)](https://github.com/c12n/swiftui-calculator/releases/download/v1.1.1/Calculator.ipa) and [FileManager 1.3.3 (27)](https://github.com/xsxs18-dev/FileManager/releases/download/build-27/FileManager-unsigned.ipa). Point the variables at the downloaded files.

```powershell
$workspace = (Resolve-Path .local/ios-24C69).Path
$calculator = '.local/phase5b/calculator.ipa'
$editor = '.local/phase5b/filemanager.ipa'
python -B iNT/tools/ipa.py --library "$workspace/Apps" install --expected-id com.c12n.calculator $calculator
python -B iNT/tools/ipa.py --library "$workspace/Apps" install --expected-id com.xsxs18.FileManager $editor
```

## Create shortcuts

Choose an existing output directory. Each command creates a new link and refuses to overwrite an existing file. The returned `home` is the writable container for a persistent app.

```powershell
$links = (New-Item -ItemType Directory -Force .local/shortcuts).FullName
$app = @{ Workspace = $workspace; App = 'com.c12n.calculator' }
./tools/ios-shortcut.ps1 @app -Output "$links/Calculator.lnk"
./tools/ios-shortcut.ps1 @app -Isolated Work -Output "$links/Calculator (Work).lnk"
./tools/ios-shortcut.ps1 @app -Temporary -Output "$links/Calculator (Temporary).lnk"
./tools/ios-shortcut.ps1 -Workspace $workspace -App com.xsxs18.FileManager -Output "$links/FileManager.lnk"
```

The links target `wsapple-window.exe`, which starts the app without a console. For console diagnostics, use the same selection with `wsapple.exe window`. Pass `--describe` to get the installation and home paths as JSON. A temporary selection returns a null home until launch.

```powershell
./wsm/target/release/wsapple.exe window --workspace $workspace --app com.c12n.calculator --isolated Work
```

| Shortcut option | CLI option | Window and data lifetime |
| --- | --- | --- |
| None | None | One window for the bundle in the default environment. Data persists. |
| `-Isolated Work` | `--isolated Work` | A separate window and persistent data for that exact environment name. |
| `-Temporary` | `--temporary` | Each open gets a new window and volume. The launcher removes that volume when the host exits. |

New launches verify the full firmware inventory. Restoring an existing persistent window only requires manifest, installation and home lookup. All environments share the versioned installation in `Apps`. Each uses its own [Phase 1 data directory](phase1.md#run-with-a-data-environment). The native host and approved helpers use the selected home. The host derives window ownership and the taskbar AppUserModelID from that directory's Windows file identity. A persistent shortcut carries the same ID. A temporary link has no fixed ID.

The launcher selects the embedded presenter or stages a private UIKit runtime as needed. Use `-Display 390x844` to specify the canvas, `-Python` to choose an interpreter, or `-HostPath` to select another native executable. The bridge still comes from `iNT/build/Runtime`. For diagnostics, `-TraceDirectory` or `--trace-dir` writes a separate log per open to an existing directory. Traces may include private app data. Forced termination of the launcher itself can leave a temporary volume behind.

## Window networking

Networking defaults to `off`. Use `-Network loopback` for services on this computer. Use `-Network client` for a trusted app that needs Windows DNS resolution and outbound access to the LAN and internet. The shortcut remembers this choice. The CLI accepts the same values with `--network`. Reopening a running window keeps the access it had at startup. Close it before switching modes in either direction.

The supported entry point is `tools/ios-shortcut.ps1`. It validates the installed app and environment by calling `wsapple.exe window --describe`, then creates a `.lnk` targeting `wsapple-window.exe`. Opening the link starts the app; opening it again asks the existing host window to restore. For command-line diagnostics, call `wsapple.exe window` directly. The `Phase5B-iOS` regression is routed through `test.ps1` to `integration/guest-apps.ps1` and then `integration/ios_windows.py`.

See [shared build and GPU checks](phase5-ios.md#optional-gpu-checks) for the Windows Vulkan backend and the application-local Metal plug-in. The application tests exercise clear and readback, shader pipelines, GPU-resident drawables and presentation. The system compositor uses its own arm64e bundle and shared-texture broker.

Install 交路查询 from a local IPA, then choose the shortcut or console command.

```powershell
$routing = '.local/phase5b/routing.ipa'
python -B iNT/tools/ipa.py --library "$workspace/Apps" install --expected-id moe.railway.ios $routing
./tools/ios-shortcut.ps1 -Workspace $workspace -App moe.railway.ios -Output "$links/交路查询.lnk" -Network client
./wsm/target/release/wsapple.exe window --workspace $workspace --app moe.railway.ios --network client
```

New iOS IPSW workspaces include the original `trustd` and certificate bundle used for public HTTPS. For an older sysroot, close its apps and add the [trust resources](../iNT/tools/firmware/trust.paths) from the same IPSW and board. This example uses iPhone14,7 build 24C69. The final offline digest check is specific to that build. Windows certificate stores stay unchanged.

```powershell
$system = (Get-Content -Raw -LiteralPath "$workspace/workspace.json" | ConvertFrom-Json).firmware.system
$ipsw = '.local/firmware/iPhone14,7_27.3_24C69_Restore.ipsw'
$assets = Get-Content iNT/tools/firmware/trust.paths
./iNT/build/iuwp-firmware.exe -device d27ap -paths -out $system $ipsw @assets
python -B iNT/tests/trust_assets.py $system
```

## Reproduce the acceptance run

Run the suite in an interactive Windows session. It verifies the IPA hashes against the [iNT compatibility catalog](../iNT/docs/compatibility.json), registers the extracted system in a disposable workspace and opens real shell links on a private Win32 desktop. It leaves personal app data and the interactive desktop alone. When saving evidence, supply the actual model and board of the guest firmware. The suite records the Windows host model and the iOS version and build separately. Omit `-Evidence` to skip saved captures.

```powershell
$guestModel = 'iPhone14,7 (d27ap)'  # Change this to match your firmware.
./test.ps1 -Suite Phase5B-iOS -IosSysroot "$workspace/firmware" -CalculatorIpa $calculator -FileManagerIpa $editor `
  -Evidence .local/phase5b/editor-evidence -ExperimentGuestModel $guestModel
```

For a workspace registered from an existing sysroot, supply that original sysroot to `-IosSysroot`. Windows x64 uses the translated `iuwp.exe`. Windows ARM64 uses `iuwp-native-arm64.exe` and checks for `backend=native` in each new window trace. Build the standalone ARM64 host and UIKit runtime with `./iNT/build.ps1 -NativeArm64` on either machine. This path has no Unicorn build or runtime dependency. When cross-building, copy the executable and the adjacent `Runtime` directory together. Run only trusted applications because the native host shares its address space with the guest. The optional online train query requires network support that the standalone native host does not implement. To repeat the separate ARM64 guest helper test after building iNT, run `python -B -m unittest discover -s iNT/tests -p ipa.py -k test_installed_app_spawns_own_helper`.

### ARM64 startup optimization and machine handoff on 2026-12-27

**Apple M2 · 4 GB · Windows 11 26H2 · Parallels Desktop**. Windows 11 Pro ARM64 build 26300, iPhone14,7 iOS 27.3 (24C69). Baseline commit `de494ff`. Optimized standalone ARM64 host SHA-256 `94b848b82e3797111e7dc78b7cf5c1e0602fe98720a0f532b1dbcf21c7568b58`. The two machines reported matching host hashes. Same traced launches, displays and renderers as the baseline below. Each row represents one fresh process per build with normal OS caching. Times are seconds to first visible paint, measured from host entry or shortcut activation. Reductions use unrounded host times.

| Application | Host before | Host after | Reduction | Shortcut before | Shortcut after |
| --- | ---: | ---: | ---: | ---: | ---: |
| Calculator, default | 46.78 | 33.87 | 27.6% | 61.58 | 46.33 |
| Calculator, isolated | 48.15 | 33.65 | 30.1% | 60.88 | 45.22 |
| Calculator, temporary 1 | 47.21 | 33.12 | 29.8% | 60.44 | 45.76 |
| Calculator, temporary 2 | 48.41 | 32.93 | 32.0% | 63.31 | 45.24 |
| FileManager | 95.58 | 62.33 | 34.8% | 109.20 | 75.08 |
| Phigros | 118.23 | 71.27 | 39.7% | — | — |

The Phase 5B shortcut suite exited 0 with five native windows, history isolation, independent cleanup, three restores, cancel and UTF-8 save. Phigros ran separately using the same offline Lavapipe configuration. The first frame was black. The first sampled logo improved from 120.46 to 72.48 s with identical PNG hashes. The optimized log still reported an asset provider error. The final title capture and Phigros exit code were not verified before the VM became unreachable. These numbers do not measure input readiness.

#### Performance diagnosis

Before optimization the first and last guest clock traps before paint spanned 46.66 s for Calculator, 95.48 s for FileManager and 117.90 s for Phigros. Nearly the entire host interval was spent running guest code and servicing it. Native arithmetic runs on the CPU, but an unsupported instruction can require Windows exception dispatch and context restoration. The shortcuts still added about 12–13 seconds before host entry.

A separate instrumented direct Calculator launch counted exceptions from startup through close. These counts include teardown. The second probe preceded the final instruction lookup cache.

| Handler entries | Baseline | Optimized probe |
| --- | ---: | ---: |
| Total including replays | 17,869,357 | 13,057,497 |
| Pointer operations including strips | 16,905,619 | 13,001,177 |
| System register reads | 906,888 | 0 |
| Darwin supervisor calls | 15,653 | 15,212 |

Thread-pointer reads use an allocated and verified Windows TLS slot with a trap fallback. Guest switches update the slot. The plain dyld ABI executes identity transforms inline. Active key B uses a bounded per-signer cache keyed by the full canonical pointer and modifier. Authentication still compares the complete signed value. The final build caches instruction lookups by PC and invalidates them on unmap. Repeated strip and active authentication operations still incur exceptions. The measurements do not separate the savings from each change.

#### Resume on another development machine

Build with PowerShell 7 and `./iNT/build.ps1 -NativeArm64`. Keep the host and adjacent Runtime together. The local firmware, app bundles, reims bridge, Vulkan driver, test evidence and SSH configuration are outside Git. Reuse the VM staging directory if available. Check the existing fast-run.log, fast-status.txt, fast-evidence, fast-verified, fast-game/startup.json, fast-game/later.png, fast-game/stdout.log and fast-game-status.txt before rerunning. The temporary scheduled task is named `WSApple-Phase5B-native-check`. Remove it after confirming completion. Follow the baseline instructions below for reproduction.

### Native startup and thread regression on 2026-12-27

**Apple M2 · 4 GB · Windows 11 26H2 · Parallels Desktop**. The VM reported Windows 11 Pro ARM64 build 26300. Guest firmware was iPhone14,7 (d27ap) iOS 27.3 build 24C69. All measurements used the same standalone native host with tracing enabled, SHA-256 `0b8f38590fe08fa7385add57f4d0e4468dd334f329d0af9dc245eb8a8639114f`.

The host interval starts at `wmain` and ends after the first successful `EndPaint` of a nonempty guest frame into a visible, non-minimized client area. The shortcut interval starts immediately before shell link activation and includes the host interval. Both use QueryPerformanceCounter. The runs used new processes without clearing Windows file caches. They do not measure physical scanout or readiness for input.

| Application and environment | Display | Host to paint (s) | Shortcut to paint (s) |
| --- | --- | ---: | ---: |
| Calculator, default | 390 × 844 | 46.78 | 61.58 |
| Calculator, isolated | 390 × 844 | 48.15 | 60.88 |
| Calculator, temporary 1 | 390 × 844 | 47.21 | 60.44 |
| Calculator, temporary 2 | 390 × 844 | 48.41 | 63.31 |
| FileManager, default | 390 × 844 | 95.58 | 109.20 |
| Phigros 4.2.0 (5), direct | 720 × 1280 | 118.23 | — |

Calculator 1.1.1 and FileManager 1.3.3 ran through the Phase 5B shortcut suite. All five windows reported native execution. Three shortcut restores retained their process and window IDs. History isolation, independent cleanup, cancel and UTF-8 save passed. The four calculator environments are separate launches with different isolation and concurrency conditions. The pthread fixture passed 20 consecutive runs with a median wall time of 0.956 s, including host startup. The firmware tests verified 42 distinct thread ports, joins and condition waiting.

Phigros ran separately with a fresh home using `integration/ios_native_startup.py`. The first paint was black. Sampling the window once per second first captured the publisher logos at 120.46 s. A later capture showed the Touch to start title screen. The log included a resource provider exception and FMOD sound errors. The run did not test gameplay. The VM had no working default Vulkan device. This run used [ARM64 Mesa Lavapipe 26.3.3](https://github.com/mmozeiko/build-mesa/releases/tag/26.3.3) through a process-local Vulkan ICD, with the ARM64 reims bridge and software readback. The game ran offline with `IUWP_METAL=1` and the guest's uncapped, pipelined, compressed texture and batch pass options enabled.


For a trusted extracted bundle with the ARM64 reims DLL and the Vulkan driver configured in the launching process, use a new output directory for each run.

```powershell
$env:IUWP_METAL = '1'
python -B integration/ios_native_startup.py --host iNT/build/iuwp-native-arm64.exe `
  --bundle $bundle --sysroot $sysroot --display 720x1280 --output $output `
  --guest-env IUWP_UNCAPPED=1 --guest-env IUWP_PIPELINED=1 `
  --guest-env IUWP_COMPRESSED_TEXTURES=1 --guest-env IUWP_BATCH_PASSES=1 `
  --timeout 450 --observe 110
```

The output contains `startup.json`, trace logs and window captures. The first nonuniform sample can include any visible content. Inspect the images to identify the application state.

### Native Windows ARM64 run on 2026-12-27

The Calculator and FileManager acceptance pair passed on Windows 11 Pro ARM64 build 26300 in Parallels on Apple Silicon, using iPhone14,7 (d27ap) iOS 27.3 build 24C69. The Python window suite ran with `--require-native` and exited with code 0. Five new windows reported native execution. Three restore operations retained both PID and HWND. The primary calculator recorded `2 + 3 = 5`, the isolated history stayed empty and two temporary homes were released independently. FileManager retained the pending edit across restoration, preserved `Start` on cancel and saved `Start中文测试` in UTF-8.

This check used the standalone ARM64 host compiled with Zig at `-O1`. Its SHA-256 was `302423dc4ffd1e9e62e67c1982f890baabb78cf269ccf4d25d9ef7f0bbeb25e7`. The optional routing and online checks were outside this run.

### Results on 2026-12-20

Windows 11 Pro x64 build 26300, PowerShell 7.7, Rust 1.100.1 MSVC, Python 3.14.5, Pillow 12.3 and the iNT Unicorn x64 host ran both unmodified ARM64 apps. The iPhone14,7 system used board d27ap and the [87 verified cache files](phase1.md#recorded-phase-1-results-on-2026-12-20). The table records native process IDs and decimal window handles from one run. Values change between runs.

| Application and environment | First PID / HWND | After opening the shortcut again | Result |
| --- | --- | --- | --- |
| Calculator, default | 25648 / 7673312 | 25648 / 7673312 | Display kept 5. History contained exactly `2 + 3 = 5`. |
| Calculator, named | 9288 / 96868076 | 9288 / 96868076 | History stayed empty. Each shortcut left the other window minimized. |
| Calculator, temporary | 50440 / 7738848 | 59116 / 2887108 | Two simultaneous windows had separate IDs. Closing each reclaimed only its own volume. |
| FileManager, default | 41032 / 7804384 | 41032 / 7804384 | The edit sheet and unsaved Chinese text survived reactivation. |

[Window checks](../integration/ios_windows.py) compared the shell link property with the host's taskbar ID and window property. No additional host window, console or error dialog appeared. Win32 mouse messages entered the calculation. Both Calculator PNGs had SHA-256 `258a4ecb725da10c189bfa8599bd03304f77dd4f1d5f6c46d682b85e365ccdf4`. The operator buttons remain pale with the CPU renderer.

[Editor checks](../integration/ios_editor.py) opened `Documents/Vault/Example.txt` containing `Start`. The test sent Win32 IME composition start, committed UTF-16 characters and composition end. It verified the displayed `取消保存` region survived reactivation. Cancel left the original bytes unchanged. Reopening the document, entering `中文测试` and choosing Save produced exactly `Start中文测试` in UTF-8, including after closing the app.

Windows 10 22H2, Windows on ARM64, manual IME candidate selection and clicking the taskbar remain unverified. This run uses iNT's standalone app runtime. The shared system service session, SpringBoard and transfer between the home screen and Windows have separate [phase checks](phases.md).

### Embedded framework regression

Rebuild the native iNT host first. Use a local, unencrypted copy of 交路查询 (EMURoutingTracker) 2.5.3 build 130 with the SHA-256 recorded under `routing` in the [compatibility catalog](../iNT/docs/compatibility.json). The IPA stays outside Git. Supply `-RoutingIpa` alone for this case or add it to the Calculator and FileManager command above to run all three.

```powershell
$routing = '.local/phase5b/routing.ipa'
./test.ps1 -Suite Phase5B-iOS -IosSysroot "$workspace/firmware" -RoutingIpa $routing `
  -Evidence .local/phase5b/routing-evidence -ExperimentGuestModel $guestModel
```

On 2026-12-21, the Windows 11 x64 host ran all three apps against iOS 27.3 (24C69). The guest's dyld found `EMURoutingTrackerFramework.framework` under `/App/Frameworks`. The earlier host returned `EACCES` from `F_ADDFILESIGS_RETURN` because 53 ordinary SHA-256 slots differed from the unencrypted file. All 85 hashes in the CodeDirectory's pre-encryption table matched, covering 346,576 bytes. The loader now checks one complete table for eligible read-only app libraries. This checks file integrity and grants no signing identity or entitlements. A separate test changed the final covered byte of a disposable copy and dyld rejected it.

The [window regression](../integration/ios_windows.py) checks that the signed range ends at the signature and that dyld maps executable code from the verified file descriptor. It clicks Favorites, minimizes the window and opens the shortcut again. The same PID and HWND retained the selected tab. The two Favorites captures matched byte for byte. After a clean exit, the installed main image, framework and app plist matched the IPA. The optional evidence files are `routing-launch.png`, `routing-favorites.png` and `routing-restored.png`.

The framework test runs offline. The separate iNT `--frame` path exhausted its default instruction budget on this app and succeeded with `--instruction-limit 3000000000`. The Windows shortcut tests used the normal window settings.

### Window restoration measurements

Use `-ActivationRepeat` with an explicit guest model label to repeat real shortcut restoration on the routing app. The test minimizes its existing window, opens the real `.lnk`, and waits until the same window displays validated Favorites content. It records every sample, P50, P95, host model, processor, Windows build, guest label, iOS build and SHA-256 digests in `activation-performance.json` under the evidence directory. The clock is Windows QueryPerformanceCounter and starts immediately before PowerShell invokes the shortcut through the Windows shell.

```powershell
./test.ps1 -Suite Phase5B-iOS -IosSysroot $system -RoutingIpa $routing `
  -Evidence .local/phase5b/performance -ActivationRepeat 30 `
  -ExperimentGuestModel 'iPhone14,7 (d27ap)'
```

On host LENOVO 21RK00A5CD with an Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, the earlier d884b1f build ran 30 real 交路查询 restorations. The same PID and HWND displayed Favorites after every restore. End-to-end P50 was 360.9511 ms and P95 was 396.5857 ms. P95 met the 500 ms target. P50 remained 60.9511 ms above the 300 ms target. These measurements include Windows shell shortcut activation and guest content readback. They are not Windows 10 22H2 results. One earlier 30-sample attempt timed out while waiting for restored content. The five-sample diagnostic and final 30-sample run passed. That JSON report is stored in the ignored `.local/phase5b/perf-d884b1f` directory on the test workstation.

On 2026-12-23, after buffering workspace manifest reads, 30 restorations on LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300 with guest iPhone14,7 (d27ap), iOS 27.3 build 24C69 reached P50 219.7208 ms and P95 237.5856 ms. Both met the targets. The report in `.local/phase5b/buffered1/activation-performance.json` includes cumulative timings for the first observed launcher log, restored window and validated Favorites content. Polling affects these observations. The harness now timestamps content before reading the timing file. The same run passed Calculator isolation, FileManager cancel and save, and a fresh online G2 query with TLS verification.

The report compares the unrounded nearest ranks against inclusive limits of 300 ms for P50 and 500 ms for P95. Each entry under `targets` includes `limit_ms` and `met`. Check both results separately from the functional exit status. An exceeded limit leaves the requested network check enabled. Run the metric tests with `./iNT/.venv/Scripts/python.exe -B -m unittest discover -s integration -p test_ios_activation.py`.

The launcher trace also reports when WSApple enters its launch path, resolves the workspace home, and starts the native process. The native host records when it enters the activation handler and requests restoration. All values in the report are relative to the shell request. The native handler can start before the parent observes that process creation returned. These fields are null for earlier binaries that lack the corresponding trace records.

### Latest acceptance on Windows 11 x64

All four runs used host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. The guest was iPhone14,7 (d27ap), iOS 27.3 build 24C69. The native runtime was built from `06199a9`. Its digest and those of the regression scripts and routing IPA matched across all four runs. The first three runs also used matching Rust launcher binaries. Cargo rebuilt the Rust launchers for the final offline repeat.

| Run on 2026-12-23 | Verified behavior | Restores | P50 | P95 |
| --- | --- | ---: | ---: | ---: |
| Routing with live G2 query | Embedded framework, same-window Favorites restoration, fresh HTTPS query with populated rows | 64 | 222.69 ms | 640.76 ms (over 500 ms) |
| Calculator, FileManager and offline routing | Calculation and isolation, temporary cleanup, Chinese text composition and cancel/save, embedded framework and same-window Favorites restoration | 64 | 216.81 ms | 255.19 ms |
| Routing with live G2 query, repeat | Same checks as the first routing run | 64 | 227.37 ms | 312.47 ms |
| Offline routing, rebuilt launchers | Embedded framework and same-window Favorites restoration | 64 | 233.63 ms | 330.32 ms |

All four functional runs passed. The G2 query ran after timing in both online runs. Eight restores in the first run took more than 500 ms. Three issued the native restore request in 165–172 ms and took another 414–513 ms to observe the window restored. The other five took 410–583 ms to issue the request. All eight passed the first Favorites capture check. The online repeat kept PID 47964 and HWND 17897190, validated every first Favorites capture and had a maximum of 337.17 ms. The final offline repeat kept PID 2532 and HWND 18156224, validated every first Favorites capture and had a maximum of 350.89 ms. The cause of the intermittent slow samples remains open. Reports and labeled captures are in the ignored workstation directory `.local/phase5b/21RK00A5CD-d27ap-24C69-mincore`.

The shared workspace loader also passed the [macOS data-volume regression](phase1.md#recheck-existing-workspaces) on the same Windows host with macOS 27.3 build 26C62, board j313ap (MacBookAir10,1). That run verified the firmware inventory and data isolation for six guest invocations. The window restoration timings above apply to iOS.

Windows 10 22H2, Windows on ARM64, manual taskbar switching and physical IME candidate selection remain unverified. The automated suite uses a private Win32 desktop. In the interactive attempt, the shell shortcut started Calculator, but the desktop capture returned the Windows lock screen. To verify taskbar switching on an unlocked desktop, perform a calculation, minimize the app, select its taskbar button and check the PID, HWND and result. For the IME check, open the FileManager test document, type pinyin using Microsoft Pinyin, select a candidate, and check cancel and save against the document bytes.

### Timing breakdown on the same Windows 11 x64 host

On 2026-12-23, a full three-IPA run with the new process timings used LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300 and guest iPhone14,7 (d27ap), iOS 27.3 build 24C69. All 64 交路查询 restores kept PID 61052 and HWND 14226874 and passed the first Favorites capture. P50 was 216.21 ms, P95 was 249.41 ms, and the maximum was 304.69 ms. The live G2 query passed after timing ended.

| Interval | P50 | P95 |
| --- | ---: | ---: |
| Shell request to launcher entry | 120.46 ms | 153.96 ms |
| Workspace lookup | 3.53 ms | 4.50 ms |
| Native process start request to activation handler entry | 48.56 ms | 58.74 ms |
| Native activation handler entry to restore request | 0.28 ms | 0.52 ms |
| Restore request to first non-minimized observation | 7.60 ms | 15.31 ms |

The interval percentiles are computed independently. The largest interval in the slowest sample was the 179.57 ms from the shell request to launcher entry. These timings do not separate shell processing from operating system process startup or argument parsing. The earlier samples above 500 ms did not recur. The report and nine labeled PNGs are under `.local/phase5b/21RK00A5CD-d27ap-24C69-activation-stages/20261223T004320Z`.

### Native Windows host selection

On 2026-12-23, two offline routing runs used LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300 and guest iPhone14,7 (d27ap), iOS 27.3 build 24C69. Both used the same launcher, host, script and IPA digests. Both mapped the embedded framework, kept the original PID and HWND on every restore, and validated Favorites on the first capture of every sample.

| Run | Restores | PID / HWND | P50 | P95 | Maximum |
| --- | ---: | --- | ---: | ---: | ---: |
| Offline, overlapping an ARM64 cross-build | 8 | 44164 / 20322492 | 342.15 ms | 1,417.17 ms | 1,417.17 ms |
| Offline repeat, after the build finished | 64 | 53780 / 13112318 | 210.41 ms | 227.94 ms | 239.78 ms |

In the slowest sample, the launcher entered at 677.65 ms, requested the native process at 687.36 ms, and the native activation handler entered at 1,378.09 ms. The concurrent build could have affected timing. The run does not establish a cause. The repeat met both targets. The matching JSON reports and three labeled PNGs per run are in the ignored workstation directories `.local/phase5b/21RK00A5CD-d27ap-24C69-host-arch` and `.local/phase5b/21RK00A5CD-d27ap-24C69-host-arch-repeat`.

The standalone TapLamp run also exercised default host selection on x64 and passed all network mode checks. The ARM64 cross-build produced ARM64 PE images for the iNT hosts and both Rust launchers. Windows ARM64 execution and Windows 10 22H2 coverage remain pending.

The full three-IPA run on `cc50b79` used the same host and guest models. Calculator retained `2 + 3 = 5` across restoration, preserved named-environment isolation, and reclaimed both temporary volumes. FileManager retained the edit sheet, preserved `Start` on cancel and saved `Start中文测试` as UTF-8. The routing app mapped its embedded framework and validated Favorites on the first capture in all 64 timed restores in PID 15580 and HWND 5703510. The live G2 query returned train and date rows after successful iOS TLS trust evaluation.

The timed restores reached P50 215.09 ms, P95 257.91 ms and a maximum of 729.71 ms. Two samples exceeded 500 ms. In both, the native host requested restoration at about 173 ms and the harness first observed the window restored at about 682 ms. The interval includes the asynchronous Windows restore and the harness observation. Both reports and all nine labeled captures are under `.local/phase5b/21RK00A5CD-d27ap-24C69-cc50b79-20261223T010329Z` on the test workstation.

### Restore message timing

The routing report records when the original window enters its restore `WM_SIZE` handler. The harness correlates that timestamp with the activation helper’s restore request after validating Favorites. A missing timestamp is recorded as `null`. The harness can observe that the window is no longer minimized before the handler runs.

On 2026-12-23, an offline run on LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300 used guest iPhone14,7 (d27ap), iOS 27.3 build 24C69. All 64 measured restores kept PID 7620 and HWND 34019068 and passed the first Favorites capture. P50 was 211.39 ms, P95 was 264.47 ms, and the maximum was 496.83 ms. Both percentile targets passed.

The restore message timestamp was available in 61 samples. Across those samples, the request-to-handler interval reached P50 2.89 ms and P95 6.75 ms. In sample 58, the helper requested restoration at 198.86 ms and the window entered the handler at 453.55 ms, an interval of 254.69 ms. The harness first observed the window no longer minimized at 448.55 ms. This locates the delay before the handler entry and leaves the cause open. Both JSON reports and all three labeled PNGs are under `.local/phase5b/21RK00A5CD-d27ap-24C69-window-size-20261223T011301Z` on the test workstation.

A subsequent full run from `50f9fe9` used the same host and guest. Calculator and FileManager passed, and all 64 routing restores preserved PID 60916, HWND 15800510 and Favorites on the first capture. P50 was 211.51 ms, P95 was 692.21 ms and the maximum was 718.71 ms. Only P50 met its limit. Of the seven samples above 500 ms, six recorded entry to `WM_SIZE` between 336.04 and 521.25 ms after the restore request. The live G2 check subsequently timed out and the suite exited 1. The two reports and eight captures are under `.local/phase5b/21RK00A5CD-d27ap-24C69-50f9fe9-20261223T011635Z`.

### Restore API comparison

On 2026-12-23, four offline routing runs used host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300 and guest iPhone14,7 (d27ap), iOS 27.3 build 24C69. Both hosts were built before the experiment. The baseline used ShowWindowAsync(SW_RESTORE). The candidate posted WM_SYSCOMMAND with SC_RESTORE to the existing window. The launcher, harness and IPA digests matched across all runs. Each run mapped the embedded framework and passed the first Favorites capture in all 64 timed restores with one PID and HWND.

| Run order | PID / HWND | P50 | P95 | Maximum | Samples without a WM_SIZE timestamp |
| --- | --- | ---: | ---: | ---: | ---: |
| Baseline 1 | 47472 / 10229422 | 227.05 ms | 274.40 ms | 315.97 ms | 11 |
| Candidate 1 | 24496 / 6166422 | 230.46 ms | 304.09 ms | 354.00 ms | 9 |
| Candidate 2 | 65272 / 21174626 | 229.34 ms | 274.35 ms | 364.58 ms | 10 |
| Baseline 2 | 11680 / 12916794 | 228.77 ms | 273.22 ms | 289.60 ms | 4 |

All four runs met both percentile targets. No sample exceeded 500 ms. The candidate showed no consistent speedup, so the runtime retains ShowWindowAsync. The previous long delays did not recur during the comparison. The four reports and twelve labeled PNGs are under .local/phase5b/21RK00A5CD-d27ap-24C69-restore-comparison-20261223T012721Z on the test workstation.

### Interactive Microsoft Pinyin check

On 2026-12-23, the unlocked Windows desktop ran real shell shortcuts from c93e3ec on host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, with guest iPhone14,7 (d27ap), iOS 27.3 build 24C69. Calculator history showed 2 + 3 = 5 before the window was minimized (PID 5140, HWND 10818114). The Computer Use window inventory did not expose the taskbar, so taskbar-button restoration remains pending.

In FileManager (PID 34944, HWND 17174484), Computer Use sent keystrokes to Microsoft Pinyin. Its candidate window showed 中文 for zhongwen, and selecting that candidate displayed Start中文 in Example.txt. Cancel preserved the original bytes (5374617274). Reopening the file, selecting 中文 again and saving wrote exactly Start中文 in UTF-8 (5374617274E4B8ADE69687). This exercised the Windows input method through injected keys. Physical keyboard coverage remains pending. The experiment label and byte checks are under .local/phase5b/21RK00A5CD-taskbar-2026-12-23/interactive-20261223T013429Z.

### Final three-IPA online acceptance on Windows 11 x64

On 2026-12-23, the full suite ran on host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, with guest iPhone14,7 (d27ap), iOS 27.3 build 24C69. Calculator passed state restoration, named environment isolation and temporary cleanup. FileManager passed edit sheet restoration, Cancel and UTF-8 Save. 交路查询 2.5.3 build 130 mapped its embedded framework and returned populated G2 train and date rows after a successful guest TLS trust evaluation. Every one of 64 timed Favorites restores passed the first capture with PID 13132 and HWND 16389562. P50 was 233.33 ms and P95 was 255.22 ms. Both limits passed. Nine PNG files embed matching host and guest labels. The experiment report, performance report and captures are under .local/phase5b/21RK00A5CD-d27ap-24C69-final-3a66b38 on the test workstation.

### Network checks

The [TapLamp shortcut regression](../integration/ios_window_network.py) checks default and explicit modes, invalid input and reactivation in both directions without contacting an external service. Adding `-RoutingTrain` to the IPA suite explicitly allows the routing app to contact its service in a fresh temporary container. Choose a train with at least three recent records.

```powershell
python -X utf8 -B integration/ios_window_network.py --sysroot $system
./test.ps1 -Suite Phase5B-iOS -IosSysroot $system -RoutingIpa $routing -RoutingTrain G2 `
  -Evidence .local/phase5b/online-evidence -ExperimentGuestModel $guestModel
```

On 2026-12-21, the x64 host resolved names through Windows and the iOS 27.3 `trustd` evaluated the server certificates. A live G2 query returned multiple trainsets and dates for Shanghai Hongqiao to Beijing South. The test checks for populated rows and a successful TLS trust evaluation. With evidence enabled it saves the checked frame as `routing-online.png` on success or the last checked frame as `routing-online-timeout.png` on a results timeout. The timeout also reports how many trust replies the guest logged during that launch.

After the full-suite timeout on 2026-12-23, a routing-only repeat on LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, with guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, returned G2 train and date rows and passed the TLS trust check. Its four labeled captures are under `.local/phase5b/21RK00A5CD-d27ap-24C69-online-diagnostics-20261223T012127Z`. The cause of the timeout, widget operation and station-pair searches remain unverified.
