# iOS system and application infrastructure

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
