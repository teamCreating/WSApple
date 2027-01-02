# P0 · Where does the time go in X1, Unicorn and WSM?

The [SwiftUI follow-up](ios-x1-swift.md) reruns both release IPAs with new native regions, writable memory handling and branch links. The measurements below describe the earlier X1.

**Optimize execution between input and composition first.** In the second Settings navigation, X1 spent a median 2,415 ms from touch down to composition and 134 ms composing the frame. Across that entire action it spent just 1.69 ms translating. Even eliminating all the measured composition work would leave most of the gap to WSM. The same pattern appears in the SwiftUI calculator. The current X1 optimization covers a family of Objective-C dispatch paths, leaving most of the guest instruction stream with the standard translator.

## First use and repeat on the same process

Times are **milliseconds**. Each cell is a median of three instrumented launches on 2027-01-02. The [27 run records](ios-x1-phase-runs.csv) contain the final pixel checks. The [108 phase observations](ios-x1-phases.csv) contain individual measurements. U is the project's patched [Unicorn 2.1.4](https://github.com/unicorn-engine/unicorn/releases/tag/2.1.4), R is [native X1](ios-x1-native.md) with memory reuse only, and W is the [WSM Dynarmic fork](ios-arm64-backend.md#six-way-comparison-with-the-wsm-fork) with JIT authentication and a 37-bit page table. The host keys apply to this study only.

| IPA and host | Launch | Through first | JIT through first | First action | Repeat | JIT in repeat | Repeat input to compose | Repeat compose |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Calculator Unicorn | 6,509.46 | 9,466.23 | 1,251.18 | 2,784.98 | 2,111.03 | 1.93 | 1,564.33 | 277.24 |
| Calculator X1 | 6,244.70 | 9,097.36 | 1,228.41 | 2,873.21 | 2,108.61 | 1.93 | 1,648.30 | 319.87 |
| Calculator WSM | 7,075.01 | 8,996.62 | 4,254.29 | 1,849.13 | 871.25 | 4.04 | 695.18 | 103.01 |
| FileManager Unicorn | 11,269.95 | 16,071.29 | 1,748.79 | 4,770.63 | 2,461.62 | 1.63 | 2,325.32 | 134.38 |
| FileManager X1 | 11,845.48 | 16,870.60 | 1,789.21 | 5,000.92 | 2,549.70 | 1.69 | 2,415.48 | 134.22 |
| FileManager WSM | 10,431.10 | 14,228.69 | 5,792.73 | 3,475.47 | 1,169.49 | 3.94 | 1,146.84 | 22.64 |
| TapLamp Unicorn | 2,835.74 | 2,943.46 | 643.36 | 103.63 | 74.53 | 0.26 | 66.34 | 8.20 |
| TapLamp X1 | 2,731.60 | 2,851.38 | 641.25 | 103.39 | 75.40 | 0.49 | 66.82 | 8.04 |
| TapLamp WSM | 3,532.46 | 3,678.79 | 2,119.69 | 119.20 | 69.25 | 0.74 | 66.93 | 2.52 |

- Calculator 1.1.1 (3) ran `7 + 5 =`, tapped AC, then did the same calculation again. FileManager 1.3.3 (27) went from My Files to Settings, back to My Files and into Settings again. TapLamp is a UIKit control that switched on, off and on again.
- Launch runs from the host engine's initial clock before guest loading to the first `submit`. Through first runs from that same start to the last submission of the first action, including the gap before the first tap. Each action starts with its first touch down and ends at the submission for its last tap. The repeat excludes the reset action. No app or JIT restart occurs during a sequence.
- Input to compose sums the intervals from each touch down to its frame's `compose`. These include guest execution, event delivery, time before release, scheduling and waits. Compose sums `compose` to `submit`, including layout, sampling and rasterization. Gaps between one submission and the next input are separate. The raw windows include JIT. Medians need not add up.
- A submission precedes final transfer and exit. The run file's `elapsed_ns` includes the outer Python launch, both actions, reset, capture and exit. The [original two-second gap](ios-x1-ipa.md) and the [P1–P4 results](ios-x1-native.md) used different endpoint definitions or binaries. Compare configurations within each series.

## Accounting for the WSM lead

In FileManager, WSM used **3.95 s more** for translation through the first action, yet saved **7.12 s** in engine work outside composition. After including the remaining costs, WSM finished **2.85 s earlier** on average. The per-round leads ranged from 2.17 to 3.74 s. This identifies the largest measured component on the new builds. It cannot assign exact costs retroactively to earlier builds.

Each entry is the mean of three within-round differences in milliseconds, **WSM minus X1**. Negative values favor WSM. The four components add to the total before rounding. Using means here retains additivity.

| Workload | All JIT | Compose excluding JIT | Engine elsewhere excluding JIT | Other elsewhere | Total |
| --- | ---: | ---: | ---: | ---: | ---: |
| Calculator through first | +3,005.85 | −211.29 | −3,442.43 | +460.05 | −187.83 |
| Calculator repeat | +5.56 | −210.85 | −1,063.64 | +12.28 | −1,256.65 |
| FileManager through first | +3,952.80 | −174.65 | −7,118.07 | +489.86 | −2,850.06 |
| FileManager repeat | +2.09 | −109.66 | −1,265.66 | +7.78 | −1,365.46 |
| TapLamp through first | +1,437.95 | −12.82 | −1,022.47 | +233.57 | +636.23 |
| TapLamp repeat | +0.69 | −5.66 | −13.57 | +12.68 | −5.86 |

The [reporter](../iNT/tools/experiments/region/phase_report.py) deducts all translation first, assigns the rest of the composition windows to composition, then separates the remaining engine work from other wall time. The latter includes time in the outer loader, host scheduling and syscall handling. Raw `paint_ms` and `compose_ms` overlap the clocks and must not be added to these components. X1's median raw paint time on repeat was 304.26 ms for Calculator and 131.75 ms for FileManager.

U and R time [block generation](../iNT/tools/unicorn/translation-cost.patch), including unwinds, and count completed translations. W times [cache misses](../iNT/tools/wsm/phase_clock.hpp) from immediately before instruction fetch through emission and publication, counting nested entries once each but timing their union. JIT includes retranslations. The engines have different block boundaries. U and R use emulation time less interrupt handlers. W uses time inside `probe_resume`, including callbacks and bridge work, leaving outer page-in handling outside. Costs include preemption. The engine column cannot distinguish generated instructions from dispatch, memory callbacks or other runtime overhead. The `engine_events` column counts TLB fills on U/R and fault returns on W, so it is meaningful only within one engine.

## SwiftUI activity before drawing

The release executables both list SwiftUI and UIKit in their Mach-O load commands. The TapLamp executable links UIKit without a direct SwiftUI dependency. To check what actually ran, the table pools three X1 runs per action and uses the nearest preceding dyld cache image for sampled guest PCs. The share is the sum of the three named image counts divided by all samples. **These percentages describe samples and cannot be converted directly to CPU time.** Swift runtime and Objective-C images are separate columns.

| Action on X1 | SwiftUI | SwiftUICore | AttributeGraph | Combined / all | Share | Before compose | In compose | libswiftCore | libobjc* |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Calculator first | 5 | 516 | 352 | 873 / 4,212 | 20.73% | 835 | 10 | 1,168 | 552 |
| Calculator repeat | 5 | 415 | 312 | 732 / 3,161 | 23.16% | 661 | 16 | 814 | 374 |
| FileManager first | 70 | 416 | 240 | 726 / 7,632 | 9.51% | 726 | 0 | 1,703 | 2,122 |
| FileManager repeat | 47 | 273 | 89 | 409 / 3,782 | 10.81% | 409 | 0 | 541 | 1,033 |
| TapLamp first | 0 | 0 | 0 | 0 / 137 | 0% | 0 | 0 | 1 | 51 |
| TapLamp repeat | 0 | 0 | 0 | 0 / 73 | 0% | 0 | 0 | 0 | 17 |

Before compose and in compose count only the three combined images. On Calculator repeat, 55 more samples landed between taps. During TapLamp launch X1 and W each sampled SwiftUICore once. No host observed any of the three images during either TapLamp action. A zero count in a short interval is weak evidence. U/R sample at existing block budget checks at least 2 ms apart. W samples at halt returns including cache invalidation, at least 2 ms apart. Those opportunities differ. Avoid reading differences in sample shares across engines as speedups.

**Next experiment.** Start with repeat input. On Calculator, SwiftUICore, AttributeGraph and libswiftCore merit separate investigation. On FileManager, the libobjc family still accounts for 27.31% of repeat samples, which includes work beyond the dispatch region. Capture block transitions and memory access costs in these intervals before picking a second graph. Recheck both apps and the UIKit control with host counters disabled. A Swift runtime sample alone cannot establish that an operation was caused by SwiftUI.

## Cross-check with only the guest clock

The [27 control runs](ios-x1-phase-control.csv) kept the guest's `CACurrentMediaTime` markers and disabled host phase counters, PC samples and compile timers. The clock starts at `loaded`, so only action intervals are compared here. The profiled orders were `URW RWU WUR`. The controls used the reverse orders `WRU UWR RUW`. Each engine took each position once per series. Times are medians in milliseconds and savings compare unrounded medians.

| Action | Unicorn | X1 | WSM | WSM time saved vs X1 | Rounds WSM beat X1 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Calculator first | 2,744.12 | 2,900.72 | 1,818.02 | 37.3% | 3 / 3 |
| Calculator repeat | 2,085.22 | 1,964.73 | 848.18 | 56.8% | 3 / 3 |
| FileManager first | 4,813.35 | 5,010.05 | 3,482.23 | 30.5% | 3 / 3 |
| FileManager repeat | 2,326.72 | 2,337.64 | 1,206.27 | 48.4% | 3 / 3 |
| TapLamp first | 99.26 | 75.81 | 103.56 | -36.6% | 1 / 3 |
| TapLamp repeat | 75.98 | 74.81 | 68.96 | 7.8% | 3 / 3 |

WSM won all three first and repeat actions against X1 on each release IPA in both series. On the control repeats WSM took 56.8% less time than X1 for Calculator and 48.4% less for FileManager. X1 and Unicorn were much closer, and their order on Calculator repeats changed across rounds. The control ran after the profile series and absolute times varied considerably. The two series corroborate the direction of the large gaps but cannot estimate measurement overhead by subtraction.

All 54 runs passed the final RGB checks with 324 frame submissions in total. A separate one-tap TapLamp check with both sets of markers disabled matched the reference output and pixels on all three hosts, with clean stderr.

## Setup, checks and limits

This was offline **Application Mode** on Windows 11 Pro x64, Intel Core Ultra 5 225H, logical CPU 6, Zig 0.14.1 and iOS 27.3 24C69. Windows 10 was not tested here. Each process had a fresh library and home, network disabled, no notifyd or pasteboard and no X1 disk cache. Runs were serial. OS file caches stayed warm and the workstation was shared. Three samples per configuration are enough to locate large recurring costs but give weak estimates of small changes.

The common host, launcher and UIKit bridge were frozen at `dce4468` before the interactive scheduling changes in `95fad4e`. The builds add these P0 counters and use the final X1 archive from `1057301`. W uses Dynarmic `f731984` with the isolated wide VM in both series. SHA-256 prefixes for U, R, profiled W, its DLL and UIKit were `03B55FFBB09E626D`, `F9B9FAAC4A1AA55B`, `174CDE245A3A0FFA`, `49018060C3A7D9DB` and `86BB315F2EA954C7`. The guest-clock control used the same U and R executables and W without the compile timer, `7CA34A19A30A00B6` with DLL `1F0DDF3CA9184188`.

Each run checked its bundle ID, process status, stdout, submit count, final dimensions and RGB SHA-256. The reporter validates marker order and checks for unexpected stderr. Both release apps logged a permission denial saving restorable state. FileManager also logged a missing SFUIRounded-Semibold font and a LastResort fallback. TapLamp had neither warning. Only the final image of each run is hashed. This does not verify every intermediate frame or app state persistence. The scripted tap study excludes live desktop presentation and GPU latency.

## Reproduce

Use the [iNT prerequisites](../iNT/README.md), the [two release archives and hashes](ios-x1-ipa.md#reproduce) and an iOS 27.3 24C69 application sysroot. The [case file](../iNT/tools/experiments/region/phase_cases.json) defines the three filenames, bundle IDs, taps and reference frames. Use a private directory for the inputs and logs. Start a fresh PowerShell 7 session at the repository root to prepare the hosts and run the parser tests.

```powershell
pwsh -NoProfile -File iNT/build.ps1 -Test
pwsh -NoProfile -File iNT/tools/experiments/region/build.ps1
pwsh -NoProfile -File iNT/tools/wsm/build.ps1 -PhaseTiming -CargoHome "$HOME/.cargo"
$py = 'iNT/.venv/Scripts/python.exe'
$p = 'iNT/tools/experiments/region'
& $py -B "$p/test_phase_report.py"
```

`-PhaseTiming` implies the WSM fork and JIT authentication, creates a private 37-bit VM copy and adds the compile clock in `iNT/.cache/wsm-phases`. Keep its executable and DLL together. For the separate control set `$wideProbe` to the [isolated 37-bit JIT-auth probe F](ios-arm64-backend.md#six-way-comparison-with-the-wsm-fork) built without the clock. Set `$sysroot` to the prepared sysroot and `$inputs` to the directory containing `calculator.ipa` and `filemanager.ipa`. With logical processor 6 available, continue in the same shell

```powershell
Copy-Item iNT/build/TapLamp.ipa $inputs
[Diagnostics.Process]::GetCurrentProcess().ProcessorAffinity = 64
$dir = Join-Path $env:LOCALAPPDATA ("iNT-P0-" + [guid]::NewGuid())
$common = @('--unicorn', 'iNT/build/iuwp.exe', '--region', 'iNT/build/x1-region/iuwp.exe',
            '--inputs', $inputs, '--sysroot', $sysroot)
& $py -B "$p/profile_runs.py" @common --wsm iNT/.cache/wsm-phases/probe.exe --output "$dir/profile"
& $py -B "$p/phase_report.py" "$dir/profile" --output "$dir/phases.csv"
& $py -B "$p/profile_runs.py" @common --wsm $wideProbe --markers-only --output "$dir/control"
& $py -B "$p/phase_report.py" "$dir/control" --markers-only --output "$dir/control.csv"
```

The [runner](../iNT/tools/experiments/region/profile_runs.py) sets guest `IUWP_FRAME_TIMING=1` for both series and host `IUWP_PROFILE_PHASES=1` only in the first. It rejects reused output manifests. For the historical build use the frozen source versions above and point `--launcher` at the matching `iNT/tools/ipa.py`. A build on the current tree measures the current runtime.
