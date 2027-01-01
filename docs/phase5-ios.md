# iOS system and application infrastructure

All iOS System Mode work uses [Lite (iDroid)](ios-system-mode.md). Full service testing is on hold. The earlier Full procedures below are historical references.

See the [Phase 5A status and runs 104–106](phase5a-ios-status.md) for historical
Full cold boot results, the limits of earlier home screen tests and
the matching replay command.

Run the commands below from the repository root in PowerShell 7.3 or newer.
Use a boot-capable system root for 5A and an application firmware root with
UIKit resources for 5B. Each run uses its own writable data.

| | Phase 5A · system | Phase 5B · independent applications |
| --- | --- | --- |
| Entry point | `-Suite Phase5A` or `Phase5A-iOS` | `-Suite Phase5B` or `Phase5B-iOS` |
| Runtime | launchd, system workers, private Mach IPC and the system panel | Windows shortcuts, per-app homes, UIKit and audio |
| Metal bundle relative to `iNT/build` | `Runtime/System/iUWPGPU.bundle` (arm64e) | `Runtime/iUWPGPU.bundle` (arm64) |
| GPU ownership | [Worker](../iNT/src/windows/gpu_process.hpp) and [broker](../iNT/src/windows/gpu_broker.hpp) carry shared textures and frame tickets | [Application callbacks](../iNT/src/windows/gpu_app.hpp) own the client and submit bounded commands |
| Evidence | `phase5a.json`, worker logs, optional panel capture | Window identity, input checks and optional activation measurements |

## Build and check without firmware

```powershell
./build.ps1 -Test -Bridge
./test.ps1 -Suite Phase5Infra
./test.ps1 -Suite Phase5A
```

`Phase5Infra` exercises module boundaries, launcher behavior, boot evidence,
window activation and Metal/audio trace parsing. It needs the iNT Python
environment and Pillow. Pass `-Case phase5b-activation` to select one group.
The runner writes individual logs and a manifest under
`iNT/build/test-results/<id>/`. The offline checks do not establish guest
readiness or interaction.

Without collection arguments, `Phase5A` runs the existing `SystemBoot` suite.
Its optional `-BootSysroot` adds the original userspace checkpoint. That
checkpoint and the collector below use different reports.

## Collect system evidence

```powershell
$run = Join-Path .local/phase5a ([guid]::NewGuid().ToString())
./test.ps1 -Suite Phase5A-iOS -IosSysroot $bootRoot -Evidence $run `
    -BootProcessLimit 64 -BootDisplay 390x844@3 -ExperimentGuestModel $guestModel
```

Supply both `-IosSysroot` and `-Evidence`. The collector creates a new
directory outside the firmware. A display without `-BootWindow` requests
a headless panel capture. Add `-BootWindow` for a visible window.
The guest model label is optional. Set `-BootTimeoutMs` and
`-BootInstructionLimit` to override the collector budgets. For window
screenshots, touch diagnostics or prepared data, use the
[collector options](../iNT/docs/TESTING.md#ios-5a-进程证据).
Check the runtime exit, verified images, first frame and interaction separately.
A failed run can still produce useful evidence.

## Exercise application windows

```powershell
./test.ps1 -Suite Phase5B-iOS -IosSysroot $ios -CalculatorIpa $calculator -FileManagerIpa $editor
```

Both phases support `-IosBuild` to select a matching host directory
for live runs. For 5B, saved evidence needs `-ExperimentGuestModel`.
See the [application guide](phase5b-ios.md) for fixture versions, activation
measurements and opt-in network checks.

## Optional GPU checks

The [DLL bindings](../iNT/src/windows/gpu.hpp) and [bundle metadata](../iNT/tests/bridge.py)
are shared. The broker additionally requires shared-texture import and adapter
identity. Keep the two bundles at their separate paths.

```powershell
./wsm/scripts/build-vgpu.ps1
$previous = $env:WSM_REIMS_DLL
try {
    $env:WSM_REIMS_DLL = (Resolve-Path wsm/target/wsm-vgpu/release/wsm_reims.dll).Path
    ./build.ps1 -Bridge -Test -SystemGpu
    ./iNT/.venv/Scripts/python.exe -B iNT/tests/gpu_bundle.py --sysroot $ios
    ./iNT/.venv/Scripts/python.exe -B iNT/tests/gpu.py $ios $env:WSM_REIMS_DLL -v
} finally {
    $env:WSM_REIMS_DLL = $previous
}
```

`-SystemGpu` stages the system plug-in. With `-Test` it also runs the GPU
worker and DirectComposition checks against an absolute DLL path. The
application bundle is built by `-Test`. For system rendering keep the DLL
configured in the boot process. For application Metal staging also set
`IUWP_METAL=1` in the application launcher environment.

### iOS Metal drawable timing

After building the application bundle, the ARM64 metalpass test and the Vulkan DLL,
run the following command with the same firmware and DLL paths as above.

```powershell
./iNT/.venv/Scripts/python.exe -B iNT/tests/gpu.py $ios $env:WSM_REIMS_DLL --drawable-benchmark
```

Use `--runtime` to select an application runtime containing the matching
`iUWPGPU.bundle` and `--host` to pin the same host executable across trials.
The guest clears a new 390 × 844 BGRA drawable to a changing color, presents it
and waits for completion. Timing covers 600 frames after 20 warmup frames.
The Windows trace counts paint calls between the guest markers on an isolated
desktop. Windows can coalesce submissions. These rates measure throughput
with tracing enabled and do not measure physical refresh or unique visible frames.

[16 trials on 24C69](ios-metal-24C69.csv) alternated the original and updated
application bundle and DLL in ABBA and BAAB order, repeated twice. Both used
the same x64 host and guest test binary. Medians across eight runs per variant were

| Metric | Original | Updated | Change |
| --- | ---: | ---: | ---: |
| Guest frames per second | 463.74 | 561.64 | +21.1% |
| Host paints per second | 457.56 | 504.54 | +10.3% |
| Elapsed time for 600 frames | 1.294 s | 1.068 s | −17.4% |
| Paint calls per 600 submissions | 593 | 539 | −9.1% |

The faster guest leaves less time for the window to paint each submission.
This clear-only workload isolates drawable presentation. It cannot establish
performance in shader-heavy games, UIKit scrolling or SpringBoard.

### GPU-resident iOS window presentation

Rebuild both the bridge DLL and the iOS host using the GPU checks above.
Windowed Metal applications automatically use the shared path when the DLL
exports `wsm_reims_scanout_v1` and the adapter supports it. The system GPU
broker can also feed its existing shared IOSurface tickets to the D3D12 presenter.
No application identifier or shader-specific rule selects this path.

The pinned Vulkan runtime imports D3D11 NT textures. The host allocates these
on the Vulkan adapter by LUID and opens the same allocations in D3D12.
The guest can address its render target but cannot name the host pool's
textures. For a newly created BGRA drawable with a final-pass hint, Vulkan
records the immutable snapshot copy in the render command buffer. Other
resident BGRA drawables use a separate GPU copy at presentation.

The producer waits for Vulkan completion before publishing a handle.
D3D12 copies the texture into a two-buffer DXGI flip chain attached to the
window's DirectComposition visual. The producer can reuse a pool slot only
after the window and pending frame let go and the queue fence retires the
copy. The pool holds at most five textures. This removes CPU pixel readback
and re-upload during supported presentation. GPU copies and a synchronous
Vulkan completion wait remain.

With tracing enabled, look for `backend=d3d12 upload=0`. The benchmark reports
`d3d12_paints` alongside total paints. On a D3D12 failure the existing D3D11
surface can display the shared frame. The application stops recycling slots
when the consumer cannot guarantee their retirement. Unavailable sharing,
legacy DLLs and explicit CPU captures use readback. CPU-backed UIKit
content keeps its original presentation path.

[16 alternating runs on 24C69](ios-d3d12-24C69.csv) used the same x64 host,
runtime, ARM64 guest and 390 × 844 clear workload. The baseline DLL was
rebuilt from 948c444. Each variant ran eight times in ABBA and BAAB order
repeated twice. These are medians with tracing enabled.

| Metric | Readback | Shared D3D12 |
| --- | ---: | ---: |
| Guest commits per second | 387.93 | 731.89 |
| Window paints per second | 373.30 | 681.03 |
| Time for 600 guest frames | 1.548 s | 0.820 s |

All 4,464 measured paints on the shared path reported zero upload bytes.
Paint counts include updates on an isolated desktop and can differ from
the number of guest submissions. These results do not measure monitor
refresh, input latency, game FPS or full system boot performance.

### Populate Phase 5A services from a matching IPSW

Start with a private copy of the boot root described above. Keep it separate
from the original and from any running guest. Build the extractor and run
the following from the repository root in PowerShell 7.

```powershell
./iNT/tools/build-firmware.ps1
./iNT/.venv/Scripts/python.exe -B iNT/tools/firmware/phase5a_services.py $ipsw $bootRoot `
    --extractor iNT/build/iuwp-firmware.exe --device d27ap
```

The tool compares SystemVersion.plist and launchd.plist byte for byte before
adding missing executables. Full extraction checks OS, AppOS and SystemOS.
It keeps the launchd database and original launch policies intact. A nonzero
exit with an absent-path list leaves extracted files available for inspection.

| D27AP 24C69 source | Registered entries | Programs present / distinct paths |
| --- | ---: | ---: |
| LaunchDaemons | 738 | 717 / 725 |
| AppExtensions and AppRemovalServices | 852 | 852 / 852 |
| SystemLibraryTreeState framework XPC bundles | 327 | 327 / 327 |
| Direct early boot helpers available on the OS volume | 11 | 11 / 11 |
| DriverKit extensions | 12 | 12 / 12 |
| Combined, deduplicated by executable path | 1,940 | 1,918 / 1,926 |

The extractor also found 15,150 of 15,240 supporting files, including
top-level public and private framework metadata. Nine plugin directories
contributed 1,025 files, 1,012 of them new to the run 31 inventory.
For run 36, 24 more service directories brought the recursive inventory
to 3,317 files, adding 2,223 distinct supporting paths. This includes
eight replicatord client descriptors, 34 PerfPowerTelemetry reports and
259 Trial namespace descriptors. AppPlaceholders contains wildcard names
that cannot be extracted as Windows filenames and is outside these counts.
All 11 SyncBundles and four SpringBoard plugins had standalone binaries.
Of 34 UserEventPlugins, 33 had standalone binaries and AppleHDQGasGauge
appeared in the dyld shared cache. Inventory alone cannot confirm loading.
The extractor's
`-framework-models` inventory covers 178 public and 1,014 private framework
resources including compiled Core Data models, model version metadata and
migration mappings. It added 1,135 files to the run 30 root. Bundle layout varies,
so a missing CodeResources path does not imply a missing executable. The SystemOS
volume supplies a separate 33,898,496-byte DriverKit shared cache with
66 images. The runtime still needs to load that cache for DriverKit
processes. The extension count measures installed files only.

One framework service shares a path with another group. The original
738 launch plists, extension point registry and foreground endpoint list
are installed. The direct helpers include tzinit, which needs the OS
timezone dataset, ICU metadata and a fresh data volume. The runtime models
its system fallback links in boot-local memory. It does not install time
zone updates. Two other observed direct commands, `/bin/sh` and
`/usr/libexec/HorizonSetup`, were absent from all three volumes and are
outside the table.

Nine jobs refer to eight program paths missing across the three volumes.
For example, `dietapplecamerad` exists in `/usr/libexec` but the job requests
`/usr/sbin/dietapplecamerad`. The extractor does not substitute a different
location. A Mach-O header check does not verify signatures, dependencies,
service readiness or a rendered frame. Collect boot evidence separately
without disabling missing jobs. No firmware is committed.

### Compare one service against the 24C69 GPU baseline

Use the local tag `baseline/24c69-rtx3050-180s` for the runtime source.
The replay script checks the local runtime in `build/regression-2ba20eb-capture`
and the original firmware in `build/phase5a-home4-root-24C69` by SHA-256.
Keep the original unchanged. Use a fresh destination for every copy and run.

```powershell
$python = './iNT/.venv/Scripts/python.exe'
& $python -B iNT/tests/boot_24c69.py build/reference-01
$candidate = 'build/powerd-root-01'
if (Test-Path $candidate) { throw 'Choose a new directory' }
Copy-Item -Recurse build/phase5a-home4-root-24C69 $candidate
& $python -B iNT/tools/firmware/phase5a_services.py $ipsw $candidate `
    --extractor iNT/build/iuwp-firmware.exe --device d27ap --launch-daemon com.apple.powerd
if ($LASTEXITCODE) { throw 'Firmware extraction failed' }
& $python -B iNT/tests/boot_24c69.py build/powerd-01 --candidate $candidate
```

Repeat `--launch-daemon` for a group. The filter selects firmware labels,
including every matching entry. It leaves the launchd database unchanged.
Close each window after the panel capture. Inspect `panel.bmp`, `phase5a.json`
and `regression.json`. This offline test uses a fresh data volume, BGRA8,
clock divisor 4, 64 processes and disables absent jobs. The 180-second
threshold applies to the captured GPU window paint. Check service startup
separately in launchd and worker traces before expanding the group.

The last passing local service root is `build/regression-24C69-battery06`.
It adds `com.apple.batteryintelligenced` to `build/regression-24C69-powerd`.
The corresponding runtime is the original tag with the two Darwin header
changes from `f59ec0b`. GPU and IPC binaries retain the reference hashes.
The service check requires a matching executable and dyld registration for
each requested label. It does not exercise the service's individual APIs.

```powershell
& $python -B iNT/tests/boot_24c69.py build/battery-replay-01 --baseline battery
```

Use `--extensions-only` with the firmware extractor to populate AppExtensions
and AppRemovalServices on a separate copy. Use `--daemons-only` for just the
LaunchDaemons table. D27AP 24C69 provides 717 of its 725 executable paths
across OS and both Cryptex overlays. The extractor reports the missing paths
and returns a failure after checking the available images.

Use `--candidate` and `--candidate-runtime` for an unpinned pair. Repeat
`--require-daemon LABEL` for all required images, including inherited services.
The wrapper records these results in `requiredImages` even if no panel appears.
If launchd reports a crash signal for a verified attempt of a required
daemon, the wrapper records its PID and startup line in `requiredCrashes`
and fails the run even if the daemon restarts. Older reports lack this
check. A successful check alone does not prove that an XPC call completed.
With both candidate paths specified, `--expanded-services` selects the expanded
IPC binaries, a 128-process limit and the original firmware job policy.
Add `--policy-fileports` to select the pinned bridge and session daemon
that share NECP policy state across authorized system services. This
option requires expanded services and leaves guest networking offline.
Use `--temp-fileports` for the newer pinned bridge with both remote send
readiness and live fileports for unlinked temporary files. Its supervisor
binds the suspended worker once, before resuming it. No native file name
or handle is passed to guest code. A fileport in a queued message keeps
the open file description alive, including its shared position.
The `--data-fileports` bridge also handles named, read-only files from
the system data volume. Its broker retains the original access and uses
the guest path only as metadata.
The GPU checks and deadline stay the same. Pinned replays reject these
candidate overrides and check the root and host hashes before launching.
The table uses host ticks from window startup to the matching visible GPU paint.
It excludes the wrapper's preflight SHA-256 scan.

| Local evidence under build/ | Services added to the reference | Result |
| --- | --- | --- |
| phase5a-regression-2ba20eb-capture-home4-bgra8-run-20261227-103231Z | None | 163.391 s |
| phase5a-powerd-01 | powerd | 163.234 s |
| phase5a-powerlog-02 | powerd, PerfPowerServices, powerlogHelperd, PerfPowerServicesExtended | No frame |
| phase5a-perfpower-03 | powerd, PerfPowerServices | No frame |
| phase5a-energy-04 | powerd and 11 energy services on the original host | No frame |
| phase5a-extensions-05 | powerd and 852 extension/removal executable paths | No frame |
| phase5a-battery-06 | powerd, batteryintelligenced on the background-capable host | 164.281 s |
| phase5a-energy-07 | Energy group on the background-capable host | No frame |
| phase5a-daemons-08 | All available daemon paths, expanded IPC | 104 verified service labels, no frame |
| phase5a-owners-09 | Extension group with expanded ownership table | No ENOSPC, no frame |
| phase5a-daemons-10 | Same daemon root with Jetsam relaunch hints | 105 verified service labels including audiomxd, no frame |
| phase5a-audio-11 | Battery root plus audiomxd | Four SIGTRAP exits in CoreFoundation, no frame |
| phase5a-modes-12 | Battery root plus powerexperienced | Three required images verified, no frame |
| phase5a-modes-13 | Same root with main host and original IPC | Three required images verified, no frame |
| phase5a-all-15 | All available programs, expanded IPC, 128 slots | tzinit exited 78, no frame |
| phase5a-all-16 | Full set plus timezone data and launch plists | tzinit could not replace fixed links, exited 78 |
| phase5a-all-17 | Same root with boot-local timezone links | tzinit exited 0, 102 verified service labels, no frame |
| phase5a-all-18 | Added service resources and DarwinDirectory records | 102 verified labels, 13 SIGTRAP exits, no frame |
| phase5a-all-19 | Same root with shared guest permission changes | 106 verified labels, 9 SIGTRAP exits, no frame |
| phase5a-all-20 | Added DriverKit extensions and cache | 102 verified labels, 8 SIGTRAP exits in the tracked jobs, no frame |
| phase5a-all-21 | Bound both XPC handshake formats and local send rights | 106 verified labels, 362/362 port matches, no frame |
| phase5a-all-22 | Captured redirected Swift fatal diagnostics | 106 verified labels, 351/351 port matches, no frame |
| phase5a-all-23 | IOKit registry root with kernel CPU type and subtype | 106 verified labels, 333/333 port matches, no frame |
| phase5a-all-24 | Entitled offline NECP policy sessions | 106 verified labels, 370/370 port matches, no frame |
| phase5a-all-25 | Framework metadata and Jetsam enforcement flags | 106 verified labels, 376/376 port matches, no frame |
| phase5a-all-26 | Transferred NECP sessions through Mach fileports | 106 verified labels, 350/350 port matches, no frame |

Replaying the crash parser on run 11 identifies PIDs 32, 50, 52 and 53.
The trap is at CoreFoundation+0x1c8630. The return address lies inside
`_CFRetain` at offset 0x254. The fifth worker had no recorded crash.
In run 12, PIDs 22 and 34 successfully looked up
`com.apple.powerexperienced.powermodesservice`. The subsequent waits
do not establish that the clients received a response. Both runs reached
the 240-second timeout. Keep the battery profile for regression testing.

Replay the complete installed set using a new evidence directory. The
collector tracks LaunchDaemons separately from extensions, framework XPC
services and direct early helpers. Many are demand-driven. The four
required labels below are checkpoints, not a complete readiness test.

```powershell
& $python -B iNT/tests/boot_24c69.py build/all-replay-01 `
    --candidate build/full5a-bundles-24C69 `
    --candidate-runtime build/regression-24C69-all48-host --expanded-services --indexed-notifications `
    --expanded-process-limit 144 `
    --require-daemon com.apple.powerd --require-daemon com.apple.batteryintelligenced `
    --require-daemon com.apple.powerexperienced --require-daemon com.apple.audiomxd
```

Run 17 verified powerd and audiomxd. It did not verify batteryintelligenced
or powerexperienced. Neither had a recorded spawn attempt before timeout.
Powerd and wcd queried IOPMPowerSource via MIG 2888 and 2889 respectively.
Both calls returned success. There were no child-table-full events.
Launchd reported SIGTRAP for 33 distinct PIDs across appprotectiond,
centaurid, contextstored, driverkitd, mobile.lockdown and terminusd.
Five apsd instances exited via SIGKILL. No panel appeared in 240 seconds.
The historical run 17 firmware root hash was
`5b6d6adacb1a4567e02eaaa5b9d60d38988620b3b630981c804f8ea55ff46055`.
The runtime built from the source in `b07e540` has SHA-256
`cf7de68bbb7f3f3d638ef3c7432b13311b3acab1409d6dae6ec9a465d8000020`.

Runs 18 and 19 shared firmware root
`51490a1119a6b8f5fecdec3b44b2215851cc7350fa4cd2b73e05d0dd5520013b`.
After restoring framework resources, appprotectiond, centaurid and
contextstored each loaded once without a recorded trap. ThermalMonitor
read the D27AP device configuration. Run 19 used runtime source `2faf772`
with executable SHA-256
`c7163e4e8dcbd4cc6524463c456f0400e99905474f08e72f39f07c9521115bea`.
All 51 fchmod and 56 fchmodat calls succeeded. Four chmod calls returned
ENOENT and 14 chmod_extended calls returned ENOSYS. The mobile.lockdown
job loaded once without a trap. Six driverkitd and three terminusd
processes trapped. The execution budget expired before the first frame.

The passing battery run recorded two successful AppleKeyStore lookups
from SpringBoard and verified the budd image. Run 19 recorded neither.
The applekeystored job had no spawn attempts in either run. In run 19
remoted loaded once and looked up its own service 14,712 times. Its
worker also logged 14,711 unsupported bsdthread_ctl SET_SELF requests
with the voucher flag. These observations do not establish causation.

Runs 20 through 24 used firmware root
`7dd8c138810b1700a1f20c336cc4326aee6c99b51ad5573405e81c420eea7ff6`.
Run 20 used the run 19 executable.
Of 724 tracked services in run 20, 102 passed image
verification, including powerd and audiomxd. Neither batteryintelligenced
nor powerexperienced had a spawn attempt. Five driverkitd and three
terminusd processes trapped. No driver extension access was observed.
The RTX 3050 was selected, but no panel capture matched a zero-upload
window paint before the 240-second timeout. The powerd and battery
baseline remains the last passing configuration.

Run 21 used `ec6307c` with host SHA-256
`0888b76c633746475e975c32fa279287affe13de9e420cf60c99699ad450a4da`.
The worker logs had 55 failed Mach connection checks in run 20 and zero
in runs 21 and 22. In run 21 remoted looked up its own listener twice
and both connections bound successfully. Run 22 used `cc04a1e` with host
SHA-256 `464f70cb80dbb8f2db931cdf0fb5cd08f0721016887a80df88022c18372b4c96`.
All five driverkitd traps followed the same architecture detection error
in Errors.swift at line 366. The embedded configuration specifies arm64e.
Driverkitd reads OSKernelCPUType and OSKernelCPUSubtype as CFNumbers
from the IOKit registry root. Run 23 adds that interface in `8de2aeb`
with host SHA-256
`dc22973ee5fd5ac4eb7483c216f6dd74828dd1dfa547379fa593fc9eb7796ff8`.

Run 23 opened the DriverExtensions directory and read the Info.plist
inside AppleCentauriAlpha.dext. No driverkitd attempt reported the
architecture error or SIGTRAP. Four workers exceeded their footprint
limit while reading AppleBCMWLAN. The fifth was waiting on IPC when
collection ended. Powerd and audiomxd passed image
verification. Batteryintelligenced, powerexperienced, budd and
applekeystored had no spawn attempts. AppleKeyStore readiness remained
false. The RTX 3050 was detected but no frame appeared in 240 seconds.

Three terminusd workers still trapped. The return address in run 22
corresponds to the policy session lock assertion in NRDPolicySessionManager.
Nehelper answered the XPC request, but its necp_session_open syscall
returned ENOSYS. The boot profile keeps networking off. Any guest policy
session implementation needs to preserve that isolation.

Run 24 used `ed12b5b` with host SHA-256
`1ab052fa4dce2940ac92e760c00aae5f0b338f1f3199018d801a3063299bb539`.
Nehelper opened all six requested sessions. All six fileport_makeport
calls returned ENOSYS, preventing transfer to the requesting process.

Run 25 used firmware root
`e05cfa06a413513ef4d1a3531cc19092fc478208f0c3607d217c8b9557ae1d92`
and runtime source `27ea95f` with host SHA-256
`b63ebaaf08d1b2708ace40ad2c449e73a4688d558f9dbd33519cce291a47106a`.
Driverkitd's setexec flags were 0x8008. Its 6 MiB threshold is fatal
only while inactive. The worker logged a soft limit crossing and continued.
Apsd found PushKit.framework after bundle metadata extraction. Both jobs
loaded once without the repeated exits seen in run 24. Terminusd still
trapped three times. AppleKeyStore readiness remained false.

Run 26 used the run 25 root and host `4f8351f`, SHA-256
`df3195b327c21c1775a3d2004de9941881af7e9babcfff95fce5855a37738ceb`.
Nehelper exported six policy fileports. The three terminusd instances
each imported a session and successfully set its priority and locked it
to the process. Adding a policy (action 1) returned ENOTSUP. The guest
does not install policies on the Windows host.

Count all launchd SIGTRAP records by label and PID when comparing boots.
The six jobs tracked since run 17 cover only part of the failures. Run 26
had 14 logd, five liveactivitiesd and three terminusd traps. Recounting
runs 23 through 25 by service and PID gave the same counts in each run.
All three run 26 terminusd instances requested a 97-byte policy with a
four-byte output and trapped at NetworkRelay+0x7f6e8. There were
no recorded SIGKILL exits. SpringBoard sent a bootstrap lookup for
RunningBoard. No matching delivery to runningboardd from SpringBoard was
observed before the 240-second timeout. Powerd and audiomxd loaded,
batteryintelligenced and powerexperienced had no spawn attempts, and
AppleKeyStore readiness remained false. No RTX 3050 panel paint passed.

Runs 27 and 27b used host `13a019a`, SHA-256
`ae74461fce79076198c69c93e2e3d51f756ae88dc21e1c0a1b63221dcba0a002`.
Run 27 stopped in libxpc.dylib+0x3d02c before terminusd added policies.
In the isolated replay, terminusd added two 97-byte policies and one
62-byte policy, then applied the guest snapshot. The session stores the
payloads without evaluating traffic. The replay timed out with 106 of
724 daemon images verified and 340 of 340 port matches. The new
`phase5a.json` field `launchdSignalExits` matched the raw count of 14 logd
and four atc exits, deduplicated by job label and PID.

Run 28 used the same firmware root and host `74fd1e8`, SHA-256
`cbbfa240229f73f67660c1fbb3a663d8ba3e7c0992c49c474b6e2ee796c73c7d`.
Previously logd_helper set the diagnostics directory mode to 0751 but
fchownat returned ENOSYS. All five fchownat calls succeeded in run 28.
Logd opened the directory and log file, then received messages from
PIDs 96 and 98. The only recorded signal exits were six liveactivitiesd
SIGTRAPs. There were 108 of 724 daemon images verified and 369 of 369
port matches. Service readiness requires separate checks. Terminusd again
added three policies and applied the snapshot. SpringBoard and runningboardd
selected the RTX 3050 Laptop GPU. Launchd replied to SpringBoard on
the lookup's reply port 0x2f03. The subsequent 52-byte connection
handshake on listener 0x3f03 timed out twice. Runningboardd did not
record a message from audit PID 27. Powerd and audiomxd loaded. Neither
batteryintelligenced nor powerexperienced had a recorded spawn attempt.
AppleKeyStore readiness remained false. No frame qualified before the run ended.

Run 29 used host `aa2ecef`, SHA-256
`9812cb1f0973d4ce72515002f104e317bb3303027ef1eedd059e1839a1444289`.
The liveactivitiesd worker matched AppleKeyStore and registered
IOGeneralInterest (MIG 2869). It remained alive until the run ended.
Keybagd's direct initializer exited 0, but AppleKeyStore
readiness was still false. There were 107 of 724 daemon images verified,
346 of 346 port matches and six atc SIGTRAPs. No frame qualified.

Run 30 used host `49db1cf`, SHA-256
`94d0a44ac2bd04ae230f402ad8619703f12c0152e0a176759d596932d663475c`.
The first capture was interrupted by the physical memory guard at
2,980 MB available. It did not produce complete collector results.
Its raw traces showed SpringBoard and runningboardd exchanging messages.
The 30b replay used the same guest, runtime and limits. Under memory
pressure the monitor requested 80 working-set trims on low-CPU workers
in this process tree. Available physical memory reached a low of 3,932 MB.
Timing is not directly comparable with untrimmed runs.
Runningboardd received six messages from SpringBoard, including the
handshake. A send-possible notification preceded a successful retry on
runningboardd's own listener 0x2e03. The collector verified 119 of 724
daemon images and 582 of 582 port matches. Powerd loaded. Audiomxd
trapped once and restarted. Neither batteryintelligenced nor
powerexperienced spawned. AppleKeyStore readiness remained false.
The 29 SIGTRAPs included three passd failures initializing a managed
object model in FinanceKit. Biomed also had a SIGKILL. No frame qualified.

Run 31 used the same host as 30b with the model resources from `b9215fd`.
The firmware root hash was
`8fd45adf8bdebcf91fddff5b355dfd0bcb12a57f0f189f8fe9633ab04f721875`.
Passd opened Finance.momd/VersionInfo.plist and 24B-474.omo. Its previous
FinanceKit fatal error did not recur. The collector verified 120 of 724
daemon images and 382 of 382 port matches. Launchd reported three atc
and two biomed SIGTRAPs with no SIGKILL. Powerd and audiomxd each loaded
once. Batteryintelligenced and powerexperienced had no spawn attempts.
Direct keybagd initialization exited 0. AppleKeyStore readiness stayed
false. Runningboardd dispatched a handshake from SpringBoard, but there
was no confirmed direct reply in SpringBoard's trace. The monitor requested
70 working-set trims. No frame qualified.

The hosts for runs 28, 29, 30b and 31 reported `instruction-budget` for
both wall-clock expiry and instruction exhaustion. Their results cannot
distinguish these causes. Since `235eeee`, separate tests exercise a 100 ms
deadline and a 1,000-instruction cap.

Runs 32 and 32b used the plugin inventory from `b2d764c` and host SHA-256
`0F24A0D649E14A50023FF0AECCD039F302B65DE5394ACF77224F8E68D500AFED`.
The memory guard interrupted both at 2,026 and 2,595 MB available
respectively. Neither capture produced complete collector results.

Run 33 used host `4dd9a8d`, SHA-256
`2D858EA886D3A4BB126B8F0CA95F26EF31BA6F095963613DBF0EF14AF1C31757`,
with root hash
`c0d9bfa6f13767c743c514afcc056e66a326bc0457f28bf7ffa571f5edf11203`.
Idle workers requested 175 working-set trims without external trimming.
Available physical memory stayed at or above 6,375 MB. The collector
verified 128 of 724 daemon images and 407 of 407 port matches. Atc verified
all 11 sync plugins and UserEventAgent verified 33 standalone plugins.
Powerd, audiomxd and applekeystored loaded. Batteryintelligenced and
powerexperienced had no spawn attempts. Direct keybagd exited 0 and
AppleKeyStore readiness remained false. Neither SpringBoard nor runningboardd
logged a direct receive from the other. All three SIGTRAPs were in biomed
after `fileport_makeport` returned EPERM on a Biome stream directory.
The wall-clock deadline expired (`budget-timeout`, exit 125) before a frame qualified.

Run 34 used the same firmware root and host `9cadc97`, SHA-256
`7CB7DE577E3487853B9C1C9952C21EF52CF347068ACEA9BD38DEF70C187B01FB`.
The collector verified 133 of 724 daemon images and 407 of 407 port
matches. Available physical memory reached 4,465 MB with 181 idle trims.
There were 12 child-table-full events. The same two required power
services still had no spawn attempts, AppleKeyStore readiness was false
and neither foreground peer logged a direct receive from the other.
Biomed exported several directory descriptors successfully. In PIDs
41, 139 and 188 it then created a read/write `.tmp.*` file (mode 0600),
unlinked it and successfully called fstat on the still-open descriptor.
Export returned ENOTSUP and `xpc_fd_create` triggered a trap. These
files need the live open file description because their names no longer
resolve. A fourth biomed received SIGKILL. Across all workers 15 of 17
`fileport_makefd` calls succeeded. Both failures supplied port zero.
Appplaceholdersyncd trapped twice at `AppPlaceholderSync+0x2bfcc`.
The run ended with
`budget-timeout` (125) and no frame. Keep the pinned powerd and battery
baseline unchanged.

Run 35 used the run 34 firmware root with host `2b48f59`, SHA-256
`415B18E75B9A727301E2267C055C211E40AC30F6B4AD0632EB15F3CA044C2295`.
In biomed PID 41, two unlink operations were followed by successful
fileport exports and imports. No Objective-C fatal messages occurred.
Biomed PIDs 41 and 147 then encountered an unmapped read in the failure
path of `setFileLimitWithError:` after `setrlimit(0x1008)` returned ENOSYS.
Both exited with SIGKILL. Appplaceholdersyncd PID 162 reached the same
trap as run 34. In all three captures the guest diagnostic at X0 was
`Sandbox token not sent from container`. Run 34 shows containermanagerd
replying to both clients before the traps. A reply alone does not establish
whether the client received the required container access.

The collector verified 132 of 724 daemon images and 471 of 471 port
matches. Runningboardd received one message from SpringBoard. There was
no confirmed direct reply. Powerd and audiomxd loaded, batteryintelligenced
and powerexperienced did not spawn and AppleKeyStore readiness stayed
false. Available memory reached 4,407 MB with 189 idle trims. No frame
qualified before `budget-timeout` (125).

Run 36 used host `9fff30c`, SHA-256
`DCAFBDD53059F3995B41FC4EE36400B87135E3687F87833FB85A1D71D330A2C6`,
and expanded root
`dd2337c7de78c05c3db54a86f6e428e7a9bffbbb5f20497d3ef48288e1e67c1c`.
Biomed set its soft descriptor limit first to 1,280 and then to 3,584
with the new hard limit of 10,240. Both calls succeeded. Two workers
subsequently trapped after exporting a linked, read-only Biome lock file
returned ENOTSUP. Configd read 11 SystemConfiguration bundle manifests,
then faulted twice at PC `0x1af70bae0`. Appplaceholdersyncd trapped once.
The collector verified 134 of 724 daemon images and 481 of 481 port
matches. Powerd and audiomxd loaded. Batteryintelligenced and
powerexperienced had no spawn attempts. Applekeystored loaded but
AppleKeyStore readiness remained false. Neither SpringBoard nor
runningboardd logged a direct receive from the other. The run reached
4,433 MB available with 187 idle trims and ended at `budget-timeout`
(125) without a qualifying frame.

Run 37 kept the run 36 root and used host `3fe9c46`, SHA-256
`ADC68234DB02183FA6308DA5B9A77C892E1296F1C850359FE4F94768184F52B1`.
Biomed survived until the deadline without the previous fileport abort.
Both descriptor limit changes succeeded. Its lock file still had a
failed flock call (ENOSYS). Configd exited twice with SIGKILL and
appplaceholdersyncd once with SIGTRAP. The collector verified 132 of
724 daemon images and 491 of 491 port matches. Neither foreground peer
recorded a direct receive from the other. Powerd and audiomxd loaded,
the two remaining required jobs had no spawn attempts and AppleKeyStore
readiness remained false. With 180 idle trims, available physical memory
reached 4,581 MB. No frame qualified before `budget-timeout` (125).

Run 38 used the same root and host `8e3f70a`, SHA-256
`BCA518A6B7C7A79A073AF184A1D9BC3FC44194E03A6C9E8353F10DAC56DD8DEE`.
Configd opened its AF_SYSTEM event socket (fd 3), set the event filter,
enabled nonblocking reads and set SO_RCVBUF successfully. Configd and
biomed stayed alive until the deadline. No unmapped reads or Objective-C
fatal messages were recorded. The offline event queue has no live host
interface feed. Its filtering and delivery tests use synthetic messages.
Both SIGTRAPs came from appplaceholdersyncd (PIDs 159 and 173).

The collector verified 130 of 724 daemon images and 474 of 474 port
matches. Powerd, audiomxd and applekeystored loaded. Batteryintelligenced
and powerexperienced had no spawn attempts. Direct keybagd exited 0,
but AppleKeyStore readiness remained false and budd was missing.
SpringBoard and runningboardd loaded without a confirmed direct receive
from each other. There were 18 child-table-full events and 159 idle
trims. Available physical memory reached 4,617 MB. The wall-clock budget
expired (125) without a qualifying frame. The expanded root remains a
candidate separate from the pinned powerd and battery baseline.

### Expanded boot pressure and power resources

The supervisor records `child-table-full=` in `startup.stderr.log`. Searching
only worker logs missed these events. The table gives the raw line counts
and first line numbers. A rejected proxy spawn does not identify a specific
service without a corresponding launchd record.

| Run | Process budget including launchd | Full table events | First line |
| --- | ---: | ---: | ---: |
| 33 | 128 | 0 | — |
| 34 | 128 | 12 | 89275 |
| 35 | 128 | 9 | 90280 |
| 36 | 128 | 15 | 86838 |
| 37 | 128 | 14 | 76951 |
| 38 | 128 | 18 | 84558 |
| 39 | 128 | 33 | 83125 |
| 40 | 144 | 0 | — |
| 41 | 144 | 0 | — |

Run 39 used the run 38 root and host `ae6eb2f`, SHA-256
`CF0206B066117007833ADF0E4986D5ADD1DF3661186292F325D9524AB685EF17`.
With adaptive idle polling, 135 of 724 daemon images were verified and
491 of 491 ports matched. Powerd and audiomxd loaded. Appplaceholdersyncd
trapped once. The supervisor recorded 178 idle trims and 127/127 child
slots in use at rejected spawns. The guest reached budget-timeout (125).

Runs 40 and 41 used root
`67f146fb1f956d4b33ac781fa93fe6cc00af498d08253c20fb7836ecb327f326`.
The D27AP OS volume supplied another 530 files across power frameworks
and Trial defaults, bringing support coverage to 15,680 of 15,770 paths.
The 1,940 registrations still reference 1,926 distinct executable paths,
of which eight were absent. Neither run logged a powerd probe of the
newly installed OSIntelligence inactivity factors. Both runs used 144
processes as the limit. Neither reached that limit, so the effect on
full-table rejections at comparable startup progress remains unknown.

Run 40 used host `4b54d1a`, SHA-256
`692862F5470664E38A5AD981404A3F080B4FEE7E5962F3792CAFA24A11454A21`.
The outer command timed out at 250 seconds with 72 verified images,
one matching port and no recorded guest shutdown.

Run 41 used host `83f3f69`, SHA-256
`034C6D3D898D69854E7B6B76C3A49A6DA5B65FCE51FAB537582F0A85918DEC19`.
SpringBoard successfully enumerated MappedImageCache/Wallpaper and
WallpaperColorBoxesCache with `getattrlistbulk` at worker lines 1107 and
1123. Both calls previously returned ENOTSUP in run 39. The collector
verified 92 images and 200 of 200 port matches. Powerd loaded, audiomxd
reached xpcproxy only, and applekeystored loaded without readiness.
The guest reached budget-timeout (125) after 89 idle trims.

Runs 39–41 produced no qualifying frame, no confirmed direct receive
between SpringBoard and runningboardd, and no recorded spawn attempts
for batteryintelligenced or powerexperienced. Keep the pinned baseline
separate. The expanded profile still defaults to 128 processes.

### CoreServices and the first preference write

Runs 42–48 used D27AP root
`fc031d1b5e1a1f356b22af5ffc7fda2d712c935df0605eb7ceaa43adc5be5c8c`
with the firmware's job policy, 144 processes including launchd, and the
same 240-second ceiling. CoreServices added 804 files. Counting registered
targets separately, 16,601 of 16,691 support paths are present. Eight
distinct executable paths remain absent from the firmware volumes checked.
The baseline stayed at `baseline/24c69-powerd-battery` (164.281 seconds).

| Run | Change | Verified daemon images / 724 | Full child table events |
| --- | --- | ---: | ---: |
| 42 | CoreServices resources and advisory flock | 138 | 0 |
| 43 | Process creation mask and permission inheritance | 140 | 0 |
| 44 | Extended permission request decoding | 132 | 0 |
| 45 | Boot-local group ACLs | 140 | 0 |
| 46 | cfprefsd creation checks | 142 | 4 |
| 47 | Indexed Mach no-senders requests | 136 | 0 |
| 48 | Display service working sets and polling | 138 | 0 |

All seven runs reached budget-timeout (125) without a qualifying panel
frame. Powerd and audiomxd loaded. Neither batteryintelligenced nor
powerexperienced had a recorded spawn attempt. Image counts are observations
at cutoff. Some services launch on demand.

Run 42 recorded 52 successful flock calls. Powerd opened its assertion
categories, timeouts and OSIntelligence inactivity factors. All key service
images loaded and direct keybagd initialization exited 0. SpringBoard had
no recorded successful AppleKeyStore lookup, so readiness remained false.
In run 43, all 321 umask calls returned the previous mask. Directory write
failures exposed missing support for the container manager's group ACLs.
In run 44, 19 staging directories requested direct and inheritable permits
for the DarwinDirectory systemusers group (299). Run 45 accepted all 22
extended permission calls and recorded eight EACCES errors, down from 16.
The group ACL implementation is limited to root-installed, single-group
permits. Other ACL shapes remain unsupported.

In run 45, cfprefsd created and removed the empty PrototypeTools plist.
Run 46 retained the 146-byte file. The daemon recorded 18 allowed write
checks for SpringBoard, and the first 21 preference request and response
sizes matched the passing capture. The check only covers new, still-open
reservations held by the verified daemon in the mobile preferences directory.
The guest writes the replacement file itself.

### Reading expanded boot reports

After recording acceptance, expanded runs write `springboard-progress.json`
and `ipc-waits.json`. The reference is `build/phase5a-battery-06`. To
reanalyze archived logs without launching a guest, run these commands from
the repository root.

```powershell
$reference = 'build/phase5a-battery-06'
$candidate = 'build/phase5a-all-46'
& $python -B iNT/tests/springboard_progress.py $reference $candidate
& $python -B iNT/tests/boot_ipc_waits.py $candidate --reference $reference
```

The progress report places the candidate in `runs[1]`. It compares service
lookup and AppleKeyStore events. A reference-only next event has no
candidate activity associated with it. Look at pending requests by PID
and thread for the last wait. Port names are local to a task. A receive
trace can represent staging before guest delivery. Reference chains use
completed, audited exchanges with matching images and signatures and are
reported separately from current-run evidence. Neither establishes deadlock.

Runs 46 and 47 shared the first eight lookup events with the baseline.
SpringBoard thread 1 had an outstanding 24-byte request with ID
`0x5b9175`. In the baseline backboardd answered this signature twice.
In both candidates the receiver could only be inferred. The next baseline
lookup was CARenderServer. Run 48 shared six events. Backboardd and
runningboardd trimmed their working sets three times in total, down from
five in each previous run. Neither tuning change demonstrated a faster boot.

At the run 48 cutoff, SpringBoard PID 27 had sent a 544-byte XPC request
at worker line 2075. Prior audited replies suggest runningboardd PID 22.
Its worker log showed 228- and 528-byte messages from PID 27, with no
matching 544-byte receipt. Runningboardd also had pending requests
associated with PerfPowerServices PID 78 and launchd. The 412-byte
request was staged in worker 78 at line 2013. The report does not
establish that those waits held up the SpringBoard request.

The passing captures show the status bar, information button and gesture
bar on the first-boot cover sheet. They do not establish welcome text,
swipe handling, Home Screen readiness or full service compatibility.
Keep the power logging candidates separate until they pass the same check.

### Expanded boot routing and capacity diagnostics (24C69)

Keep the battery runtime and its 164.281 s RTX 3050 capture pinned. The
expanded candidate uses the same firmware job policy across process limits.
The host process limit includes launchd. A limit of 128 therefore permits
127 children. Runs 49 onward use a separate evidence directory on D:.

* `--indexed-notifications` reproduces the bridge used by run 49.
* `--short-scans` selects the run 50/51 bridge. Sender and fileport scans
  return as soon as every candidate has a live holder.
* `--handoff-wake` selects the run 52 bridge. A transferred receive right
  with a nonempty queue signals the new owner's event. This option also
  records host queue activity for message IDs 0x5b9175 and 0x5b91d9.

In `ipc-waits.json`, match kernelRoutes by sequence within one boot.
An enqueue owner can differ from the eventual receiver. An enqueue with
no observed dequeue at cutoff leaves delivery unknown. Confirm a reply
against both worker traces, since the same port can be reused. No host
queue sequence or owner is added to the guest packet.

`boot-timing.json` groups launchd clock intervals into 20-second windows.
The time covering a spawn includes unrelated work and host scheduling.
The report retains the last complete cumulative poll sample per worker.
The fullTable count and spawnPressure errors measure different things.
The latter uses the recent errors retained in phase5a.json, including
services that succeeded on a different attempt. Run the following on an
existing evidence directory to refresh the analysis without starting a boot.

```powershell
$run = 'D:/iUWP-build/build/phase5a-all-53'
iNT/.venv/Scripts/python.exe -B iNT/tests/boot_timing.py $run
iNT/.venv/Scripts/python.exe -B iNT/tests/boot_ipc_waits.py $run --reference build/phase5a-battery-06
iNT/.venv/Scripts/python.exe -B iNT/tests/springboard_progress.py build/phase5a-battery-06 $run
```

Runs 49 and 50 reached eight SpringBoard events. Run 51 was interrupted
by the commit guard. Runs 52 and 53 at 128 processes reached 41 events,
including a successful AppleKeyStore lookup and two exchanges with
backboardd. Run 52 produced phase5a.json before the resource guard
interrupted collection. In run 53, dmd failed to spawn with error 35
and SpringBoard requested com.apple.dmd.policy. The host also reached
127 children. The 32 MiB translation cache limit applied to background
workers in run 53. Run 54 at 144 processes hit the physical memory guard.
None of these runs established a panel frame.

In the battery reference, dasd requested the thermalprediction service
before batteryintelligenced launched. In runs 52 and 53 the last observed
dasd lookup was com.apple.coreduetd.context. No batteryintelligenced
spawn attempt was recorded. Check demand separately from spawn failure.

At 136 processes, run 55 verified 148 service images. Powerd, audiomxd
and powerexperienced loaded. SpringBoard reached 15 semantic events and
one successful AppleKeyStore lookup. Dmd still had five recorded launch
errors and no verified image. The child table reached 135/135. Minimum
available physical memory was 3816 MiB and minimum commit headroom was
8257 MiB. The run timed out at 240 seconds without a panel frame.
The higher image count did not predict further SpringBoard progress.

### Expanded worker memory and service admission

`--compact-staging` pins the bridge that uses checked guest pages for IPC
buffers without allocating the CPU direct-access table. The run 56 host
also shares immutable, unslid R and RX cache mappings through read-only
Windows views. Guest page accounting and virtual protection checks still
apply to each fault. The `boot-dyld` samples count pages seen by individual
workers. Summing them across exited and replacement workers does not
measure simultaneous resident memory.

| Run | Process limit | Verified images | Minimum free physical MiB | Minimum commit headroom MiB | SpringBoard events |
| --- | ---: | ---: | ---: | ---: | ---: |
| 55 | 136 | 148 | 3816 | 8257 | 15 |
| 56 | 136 | 148 | 4962 | 14650 | 15 |
| 57 | 144 | 155 | 7595 | 14354 | 8 |
| 58 | 160 | 157 | 4913 | 13671 | 8 |
| 59 | 160 | 161 | 4271 | 13198 | 8 |

The run 57 host releases the worker input vector after copying the
executable and dyld segments and computing the startup hash. Run 58 reused
that host. Dmd started in runs 57–59. In run 57 it received an audiomxd
connection and data. In run 58 the display requests reached a launchd
queue with no observed dequeue. The process table did not fill.
Run 59 temporarily raised the three display workers' emulation threads
one level during guest execution. This did not advance SpringBoard's
event count. Powerd, powerexperienced and audiomxd were verified, while
batteryintelligenced had no recorded launch attempt. All five runs timed
out without a panel frame. The 164.281 s battery capture remains the
regression reference.

### Expanded 24C69 runs 60–68

These runs keep the firmware launch policy. Image verification measures
executable identity. It does not establish service check-in, a reply to a
specific request, or readiness to present a frame.

| Run | Process limit | Verified images | SpringBoard events | Observation |
| --- | ---: | ---: | ---: | --- |
| 60 | 160 | 105 | 8 | Interleaved diagnostics lost records. Offline replay recovered 156 verifications. |
| 61 | 160 | 172 | 41 | Separate route stream, bounded sender wakes and worker backoff. AKS queried. |
| 62 | 160 | 170 | 41 | Launchd scheduling change, five table-full events. |
| 63 | 160 | 170 | 41 | Transfer tracing, thread I/O policy and local socket pairs. |
| 64 | 160 | 171 | 41 | Added audio resources from the IPSW. |
| 65 | 160 | 170 | 41 | Added 253 location resources. A successful file open does not prove check-in. |
| 66 | 176 | 171 | 33 | Four required images verified. Launchd trapped after an AudioSession send-right export failed. |
| 67 | 176 | — | — | Early launchd_cache_loader spawn failed with ENOTSUP. |
| 68 | 176 | 175 | 41 | Four required images verified. No panel frame before the time limit. |

Run 68 used host SHA-256
`2d5c398eda51e4d6f44cfb027f501b7981215c3a7fc0a4d85bd1e6ab3fc8273d`
and the run 65 root. Free physical and commit headroom reached minima of
7102 and 11555 MiB. The same memory-entry permission 0x400043 occurs
both for launchd's registered allocation and for anonymous shared audio
buffers. Only the latter use the live session view. The registered
allocation must retain its spawn-inheritable section.

To repeat the expanded checks, pass `--expanded-services`,
`--expanded-process-limit 176`, `--transfer-routes` and a separate
`--require-daemon` for each of `com.apple.powerd`,
`com.apple.powerexperienced`, `com.apple.batteryintelligenced` and
`com.apple.audiomxd`. Use a new capture directory for each boot.
Inspect the shutdown reason alongside the exit code. Both a guest trap
and a budget timeout can return 125. Keep the 164.281 s powerd capture
as the display regression reference.

The display-list request did receive a long reply at 175.29 s in run
68, after panel power at 171.02 s. The next wait spans multiple threads.
SpringBoard's worker sent 264 bytes on the lsd.mapdb connection at
178.14 s. LaunchServices received the handshake but was still scanning
application bundles at 240.55 s. The reference boot received the mapped
database and woke SpringBoard's main thread. A successful dmd.policy
lookup just before the main-thread wait does not identify its owner.

### Expanded 24C69 runs 69–79

The test root still has 76 application bundles. The cold scan column
counts distinct successful Info.plist opens from the verified lsd worker.
Neither an open nor a completed scan proves that SpringBoard received a
database. The powerd reference scanned six bundles. All completed runs
below ended at 41 SpringBoard events without a frame.

| Run | Process limit | Verified images | Cold scan | Change or observation |
| --- | ---: | ---: | ---: | --- |
| 69 | 176 | 172 | 44 | The new data directory was present and securityd created the database. |
| 70 | 176 | 171 | 41 | LaunchServices ran without an idle working-set trim. |
| 71 | 176 | 173 | 46 | The lsd translator used a 128 MiB code cache. |
| 72 | 176 | 170 | 69 | installd started responding sooner. The first app opened at 133.13 s. |
| 73 | 176 | 171 | 46 | Same executable with CPU profiling. The first app opened at 174.20 s. |
| 74 | 176 | 175 | 17 | Fresh data and trace files on NVMe. Worker startup slowed. |
| 75 | 176 | — | — | Physical headroom fell to 2977 MiB. The monitor stopped this run. |
| 76 | 160 | 170 | 39 | Worker timing recorded 456 initial and replacement images. |
| 77 | 160 | 171 | 40 | Temporary entry priority. The display list returned at 127.19 s. |
| 78 | 160 | 171 | 46 | Deferred GPU clients. The 21 exec loads in the 10–10.2 s band fell to zero. |
| 79 | 160 | 171 | 45 | Host GPU readback and both observed guest clear calls succeeded. |

The data-volume initializer uses the 24C69 service identity 64:64 and
mode 0700 observed on seven securityd-created directories. The extracted
OS did not include a factory permissions manifest for that directory.
Creation is exclusive. An existing directory keeps its owner and mode.

For profiling, set IUWP_PROFILE_TRANSLATION=1 only for the test process.
In boot-timing.json, process CPU includes earlier execs and the timing
categories overlap. Exclude explicitly suspended children when comparing
creation age. For comparable classes, creation age P95 fell from 13.34 s
in run 76 to 7.58 s in run 77. The wait includes Windows image startup
and scheduling before the child reaches its host entry point.

Run 79 used host SHA-256
`53b02fc0be18ddcee25df6bf451acb1268efe8015b5a62fb8f1f8f2d18ed1aa0`.
The host performed a real red-pixel readback in 15 ms. The independent
backboardd clear took 0 ms for the lock and 47 ms for the reply.
No SpringBoard clear or presentation ticket followed. Its 264-byte
request was still queued at lsd. The accepted reference remains 164.281 s.

### Extended cold boot diagnostics on D27AP 24C69

These runs used fresh data volumes and longer observation windows. None
produced a stable panel frame. The 164.281 s powerd reference on the
RTX 3050 and the standard cold boot acceptance checks remain unchanged.
Image verification confirms that the requested executable loaded. A
service can still exit or fail to answer requests after this point.

| Run | Budget (s) | Process limit | Verified images | SpringBoard events | Last observed progress |
| --- | ---: | ---: | ---: | ---: | --- |
| 80 | 480 | 160 | 177 | 41 | LaunchServices reached 148 of 340 extensions. |
| 81 | 1200 | 152 | 171 | 150 | SpringBoard received the database mapping at 586.25 s. The table filled 784 times. |
| 82 | 1200 | 192 | 195 | 162 | Mapping at 730.66 s, inboxupdaterd reply and GPU clear at 1033.52 s. No full table events. |
| 84 | 2100 | 192 | 204 | 147 | Mapping at 882.16 s. The final purplebuddy.budd.xpc lookup was pending at cutoff. Nine full table events. |

Run 81 lacked verification of batteryintelligenced. Runs 80, 82 and 84
verified powerd, batteryintelligenced, powerexperienced and audiomxd.
For expanded services, the optional `--expanded-process-limit` accepts
128 through 224. Above 176 the host can trim idle background working sets
over 40 MiB when free physical memory falls below 8 GiB. Run 84 had at
least 4046 MiB physical and 7797 MiB commit headroom. The monitor stops
the run below 3 GiB physical or 6 GiB commit headroom.

Run 84 included workqueue memory pressure notifications and preservation
of the guest working directory across system exec. During the first
1200 s, repeat launches fell from 449 in run 82 to 372 in run 84.
The 85 earlier working-directory failures disappeared. More workers
stayed alive, with 187 slots occupied at 1200 s compared with 172.
This did not improve cold indexing time. Both LaunchServices stores were
renamed successfully at 877.74 and 880.66 s. The 264-byte request was
dequeued at 881.02 s and SpringBoard woke at 882.51 s. All six
MobileGestalt lookups completed, including business replies from
the same helper process. The final pending lookup alone does not
establish a permanent wait.

Between receipt of the mapping and the first purplebuddy.budd.xpc request,
the SpringBoard main thread completed 212 waits in both runs, including
81 replies from PID 1. The interval grew from 247 s in run 82 to 1193 s
in run 84. In one sample, the pluginkit.pkd request spent roughly 44 s
waiting for launchd to dequeue it. Investigate delivery and handling time
separately before attributing the delay to the requested service.

### D27AP 24C69 service startup and Setup handoff, runs 85–93

Keep the 164.281 s RTX 3050 powerd run as the reference. Use a fresh
candidate overlay for every run. The 240 s acceptance runs and the longer
diagnostics below use different time limits. No run through 92 produced
a stable system panel. A verified image only confirms the executable.
A Metal clear alone does not establish that Setup rendered the panel.

| Run | Limit (s) | Verified images | Last useful evidence |
| --- | ---: | ---: | --- |
| 85 | 240 | 179 | 37 SpringBoard events |
| 86 | 240 | 180 | 41 SpringBoard events |
| 87 | 1200 | 207 | LaunchServices mapping at 751 s, clear at 986 s |
| 88 | 2100 | 213 | PosterBoard stopped after mkdirat returned EAGAIN |
| 90 | 2400 | 214 | Setup request at 2016 s, SpringBoard handled it after Setup died |
| 92 | 2400 | 214 | Setup received 2380 bytes at 1027 s, then waited on profiled |

Runs 85 and 86 did not observe an on-demand batteryintelligenced launch.
The four required images appeared in each longer run above. Runs 89 and
91 were intermediate builds. The empty INFO_FILTER load command now lets
watchdogd load, but the guest still lacks its IOWatchdog device.

After shortening the metadata lock in run 90, PosterBoard completed 399
directory operations and iconservicesagent answered all five observed
SpringBoard calls. Run 92 used negotiated batches of up to 2048 names
and foreground scheduling. SpringBoard obtained two successful AKS
replies. Its 165 later PurplePPTServer queries were repeats after Setup
exited. Count them separately from forward progress.

For run 93, follow the 152-byte Setup request, the 2380-byte SpringBoard
response and the next 532-byte call to profiled. Compare the dequeue and
reply times with the watchdog deadline. Run 92 spent about 43 s between
the SpringBoard reply and the profiled call, versus 4.25 s in the reference.
The receiver dequeued the call but no reply was observed before Setup died.
Earlier tccd timeouts alone cannot explain that gap. Other profiled calls
did complete. When looking for the RBS task-name reply, pair requests by
SpringBoard reply port so unrelated calls on other threads can interleave.

### Expanded D27AP evidence through run 97

Keep the reference tag baseline/24c69-powerd-battery unchanged. For the
expanded candidate through run 97 use --sender-hints, --expanded-services and
--expanded-process-limit 192. Keep the four --require-daemon arguments.
Set IUWP_PROFILE_TRANSLATION=1 for the optional counters. Each test uses
a fresh data volume. Do not import a LaunchServices database.

| Run | Limit (s) | Verified service images | Outcome |
| --- | ---: | ---: | --- |
| 93 | 1500 | 214 | Setup 675 reached profiled and died at 1381 s |
| 94 | 240 | 170 | identityservicesd passed its old fault site. The poll trace split the audiomxd spawn line |
| 95 | 240 | 180 | Separate poll log. audiomxd verified. No batteryintelligenced attempt |
| 96 | 240 | 185 | D27 media plist opened. Battery service proxy started near 220 s |
| 97 | 240 | 186 | All four required images verified. No Setup launch or panel |

In run 97 the adapter was the RTX 3050 Laptop GPU. Zero-upload presentation
requires a matching system paint in that same run. No run in this table
satisfies the 180 s requirement. The IOMFB loader still exited 1 after its
fd probes returned 0x19 (ENOTTY). Neither the plist nor the ioctl change
by itself resolved that exit.

**Cold-start timing.** In run 96, lsd 109 sent a 252-byte request around
103 s. installd 174 dequeued it at 145.34 s and replied at 146.84 s.
Only 26 applications had been visited at 180 s. At the last full sample
the lsd image had elapsed 186.25 s with 43.48 s of process CPU and 122.70 s
in scheduler waits. The process CPU includes system calls. Compare
boot-timing.json launchServices, cpuSamples and serverPolls separately.
Do not add overlapping timings. Server counters aggregate 1024-call
windows in boot-polls.log and omit partial windows.

**Setup dependency.** In run 93, profiled 135 looked up com.apple.tccd at
about 195 s. Its 52-byte handshake on local listener 7103 timed out twice.
Thread 2 waited on 3003. No later writable notification was observed.
All 19 tccd launches passed setexec and then failed to locate a sandbox
profile before check-in. Both ordinary profile paths were absent. The
Sandbox selector 0x16 returned ENOSYS before those probes. The trace alone
does not specify the contract for installing or enforcing the profile.
Preserve the original policy and Mach queue contents.

Setup received its SpringBoard reply, then sent 532 bytes at 1354.716 s.
A different profiled worker dequeued it at 1354.756 s. The expected 96-byte
response was absent when RunningBoard terminated Setup at 1381.5 s.
Use ipc-waits.json xpcHandshakes and otherWaits alongside the worker
trace. A nearby lookup is a candidate association only. AKS succeeded
twice in that run. A later wait cannot be diagnosed from AKS readiness
alone.

### Expanded cold boots after run 97

The powerd reference remains at `baseline/24c69-powerd-battery` (0bae8b4).
Its stable frame at 164.281 s is a separate measurement. For these expanded
runs the guest receives the firmware job policy, 192 process slots, a fresh
data volume and the normal 240 s execution budget. Acceptance still requires
a stable system frame within 180 s and an RTX 3050 system paint with zero
upload in that run. An adapter selection or a 1x1 probe cannot establish this.

| Run | Verified images / 724 | SpringBoard event 41 (s) | App scans by 180 s | App 76 (s) |
| --- | ---: | ---: | ---: | ---: |
| 98 | 185 | 193.85 | 45 | 209.05 |
| 99b | 188 | 175.21 | 38 | 222.94 |
| 100 | 187 | 148.17 | 41 | 216.83 |
| 101 | 186 | 129.37 | 41 | 216.90 |
| 102 | 184 | 140.26 | 38 | 223.79 |
| 103 | 186 | 128.74 | 43 | 221.65 |

Run 99 stopped during host counter validation. The repeat used the same
runtime and firmware. Each verified image denotes a successful exec.
In 101 through 103 only the proxy for batteryintelligenced appeared before the
budget expired. A proxy alone cannot establish daemon startup or a crash.
None of the completed runs above reached Setup or a system paint.

**Reading the wait chain.** Event 41 is the dmd.policy lookup. In 98 its
reply was delivered. The outstanding 264-byte LaunchServices map request
had already been sent on another thread. Match the Mach reply right,
audit identity and route sequence before attributing a main-thread wait
to the last lookup. A 12-byte descriptor can become 16 bytes in transport.
In 98 the Biome response was 384 bytes on send and 388 in the queue.
The 432-byte BackBoard request spent about 43.3 s waiting for reception,
then about 2.3 s in service. In 100 the whole exchange took at most 38 ms.

**Reproducing the storage comparison.** Use `--fresh-data-dir` on
`boot_24c69.py --expanded-services` to place the new data volume on a
different disk. Specify an unused directory with an existing parent.
Keep evidence separate. Runs 100 and 101 used the same host and firmware.
Moving just the guest data to NVMe reduced 11 lsd fsync calls from 4.398 s
to 0.035 s. The time to application 76 was effectively unchanged.

**Interpreting the timing report.** In `boot-timing.json`, `cpuSamples`
includes the largest interval left after process CPU and explicit waits.
Page faults include soft faults and process I/O includes non-disk operations.
The `indexProviders` entries group completed traps by PID and exec version.
The successful rename breakdown separates source lookup, destination
lookup, NT submission, cleanup and trace flush. The slowest row is a
single operation. All durations can include host preemption.
In 102 ordinary containermanagerd spent 29.80 s in 74 sampled rename
calls. Across the two container services there were 99 successful identity
writes, 207 matching reads and 396 removals of absent legacy keys that
reported ENOATTR. These attributes live only within one boot tree.

In 103 the ordinary container service spent 32.567 s in the NT submission
stage across 70 successful renames. Source and target lookup together
took 0.106 s, cleanup 0.125 s and log flushing under 0.002 s. Only 48
of those commits were inside the measured LaunchServices request windows
up to application 76. Their combined submission time was 19.384 s.
A separate 64-directory fixture on the idle NVMe drive took 0.064 s
in the same submission stage. This does not establish the cause of the
outliers under load.
