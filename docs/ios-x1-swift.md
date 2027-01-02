# X1 on SwiftUI workloads · Native regions, memory and indirect branches

**The optimized X1 finished the full Calculator and FileManager runs 37.6% and 31.8% sooner than WSM**, using medians. Against the previous X1 the reductions were 44.1% and 41.9%. The new X1 beat WSM on all eight first actions and seven of eight repeats across these two apps. WSM remained ahead on every repeat of the UIKit control. X1 is opt-in and still relies on Unicorn for translation outside the supported graphs.

## Application Mode results

All times are **milliseconds**, lower is better. Each time is the median of four fresh processes on 2027-01-02. All four engines used the same launch and guest runtime snapshot in the [main comparison](ios-x1-swift.csv). U is iNT's patched [Unicorn 2.1.4](https://github.com/unicorn-engine/unicorn/releases/tag/2.1.4), B is [the previous X1](ios-x1-phases.md), R is X1 with all three changes, and W is the [WSM Dynarmic fork](ios-arm64-backend.md#six-way-comparison-with-the-wsm-fork) at `f731984` with JIT authentication and a private 37-bit page table. The [WSM tree checked for this study](https://github.com/teamCreating/wsm/tree/d3c26310fa4c2d42900e952988d1a53e191466a5/vendor) pins that fork revision. W uses the iNT loader and runtime, so the comparison covers the engine integration. The two rightmost columns come from a [separate paired series](ios-x1-swift-memory.csv). M adds only writable RAM handling to B. Compare M with the R **in that pair**. Wins count rounds in which R finished sooner than W in the main series.

| App and interval | U | B | R | W | R wins vs W | Pair M | Pair R |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Calculator through first | 8,973.36 | 8,927.00 | 5,141.72 | 8,289.40 | 4 / 4 | 5,238.91 | 5,066.84 |
| Calculator first | 2,755.76 | 2,897.17 | 1,482.70 | 1,967.16 | 4 / 4 | 1,516.31 | 1,465.50 |
| Calculator repeat | 2,148.16 | 2,060.86 | 841.38 | 1,017.87 | 4 / 4 | 987.50 | 983.32 |
| Calculator whole run | 12,340.11 | 12,356.95 | 6,907.97 | 11,061.75 | 4 / 4 | 7,208.91 | 6,985.01 |
| FileManager through first | 16,338.55 | 15,580.45 | 9,614.86 | 14,236.86 | 4 / 4 | 9,984.42 | 10,305.97 |
| FileManager first | 5,590.11 | 4,571.12 | 2,760.29 | 4,126.80 | 4 / 4 | 3,310.77 | 3,460.10 |
| FileManager repeat | 2,716.47 | 2,563.41 | 1,079.15 | 1,236.09 | 3 / 4 | 1,182.60 | 1,214.86 |
| FileManager whole run | 22,307.64 | 21,851.07 | 12,705.31 | 18,636.86 | 4 / 4 | 13,276.46 | 13,368.68 |
| TapLamp through first | 2,547.62 | 2,702.52 | 2,022.00 | 3,208.62 | 4 / 4 | 1,937.54 | 1,945.33 |
| TapLamp first | 101.38 | 105.12 | 85.19 | 115.67 | 4 / 4 | 72.10 | 85.25 |
| TapLamp repeat | 75.28 | 75.86 | 70.81 | 69.65 | 0 / 4 | 70.38 | 70.36 |
| TapLamp whole run | 3,476.00 | 3,663.67 | 2,935.46 | 4,548.14 | 4 / 4 | 2,792.67 | 2,791.74 |

- **Calculator 1.1.1 (3)** entered `7 + 5 =`, cleared with AC and repeated. **FileManager 1.3.3 (27)** went from My Files to Settings, back and into Settings again. Both release IPAs link SwiftUI and UIKit. **TapLamp** is a UIKit control that toggled on, off and on again.
- **Through first** starts at the guest's `loaded` marker and ends with the last `submit` of the first action. It omits early host and guest startup. The profiled [P0](ios-x1-phases.md) series started earlier. **First** and **repeat** start at the first touch down of each action and end at its last submission. Repeat runs in the same process after reset and excludes the reset itself.
- **Whole run** includes the Python launch, guest loading, initial frame, both actions, reset, final BMP transfer and exit. Installation and hash verification happen outside this interval. The guest clock excludes desktop presentation and GPU latency. This is a scripted interaction benchmark and cannot measure display FPS.
- The order was `RWBU WURB UBWR BRUW`. Each host ran once in each position per app and each ordered pair of neighbors occurred once. The second series ran `MR RM RM MR`. Only guest markers were enabled. Host profilers, region statistics and persistent code reuse were off. The OS file cache stayed warm. A shared workstation and small samples limit estimates of close differences.

## What changed on the SwiftUI paths

The [P0 sample distribution](ios-x1-phases.md#swiftui-activity-before-drawing) put most SwiftUI, SwiftUICore and AttributeGraph activity before composition. We sampled the repeated actions, inspected recurring instruction sequences in the local system images and selected two generic graphs. The optimizer matches A64 semantics without using framework names, application identities, fixed object layouts or firmware addresses.

1. **Swift runtime and UI graph traversal.** The [decoder](../iNT/tools/experiments/region/x1-fields.inc) recognizes the nonnegative arm of an `ADDS / B.MI` update with `MOV / CAS{A,L,AL} / CMP / B.EQ` in libswiftCore and a mask test followed by `LDR / CBNZ` in SwiftUICore. The first pattern occurs in reference-count style updates and the second follows linked fields. Counts include every matching image. They cannot identify individual Swift calls or prove that every match came from SwiftUI.
2. **Cross-block execution and memory.** Each eligible [indirect site](../iNT/tools/experiments/region/links.patch) can link two checked guest PCs with independently resettable jumps. Other destinations still use lookup. A global invalid-access handler was keeping even successful writes on the slow path. After the ordinary checks, [the RAM patch](../iNT/tools/experiments/region/writable.patch) clears the dirty-tracking flag only on the current matching 16 KiB identity translation. It excludes the dyld cache, executable pages, snapshots, non-RAM mappings and valid-access observers. Fault callbacks remain installed. Re-protection and unmapping invalidate the fast path.
3. **Native x64 coverage.** The [emitter](../iNT/tools/experiments/region/x1-x64.inc) checks live read and, for atomic updates, write tags and alignment before charging the guest budget. It emits a load or locked compare-exchange, writes back the observed value and derives ARM flags for the compare. Cache misses, stop requests and unsuitable memory return to the original instruction path. The initial load stays with Unicorn. Same-page look-ahead bytes participate in code invalidation. Cached bodies contain no absolute process addresses.

In [separate diagnostic launches](ios-x1-swift-counters.csv), adding the regions and links alone produced **zero native CAS operations**. The two IPAs recorded 1,021,369 and 703,924 memory exits. With writable RAM handling, Calculator executed 938,527 native compare-exchanges and 125,221 field loads with 1,552 memory exits. FileManager executed 698,786 and 990,481 with 2,495 exits. Ten distinct native bodies covered 70 and 82 sites respectively. `second_link` counts training events and `writable` counts promotions. Neither is a hit count. `changed` counts compare failures, zero in these runs and exercised separately by tests. Blank fields indicate absent instrumentation.

## Which work became cheaper?

For repeated Calculator input, the median sum of touch down to composition fell from 1,552.59 ms on B to 690.50 ms on R. Composition through submission fell from 302.26 to 71.65 ms. On repeated Settings navigation the corresponding times fell from 2,434.33 to 1,047.95 ms and from 129.08 to 26.38 ms. **Most of the time saved was before drawing.** W still composed the repeated Settings frame faster at 23.24 ms. Input windows include event delivery, scheduling and waits. Gaps between submissions and subsequent touches are separate. Medians need not add up.

Whole-run savings over W ranged from 2.91 to 5.55 seconds for Calculator and from 3.55 to 7.93 seconds for FileManager in individual rounds. Repeat margins were less consistent. Calculator finished 30 to 332 ms sooner. In FileManager, R finished 411, 5 and 373 ms sooner in the first three rounds, then 155 ms later. Four rounds on two app workflows do not establish a general ordering for SwiftUI.

**The memory-only control came close to the full result.** Adding both the native regions and the second indirect link to M reduced Calculator's whole-run median by 3.1% and won four rounds. It increased FileManager's by 0.7% and won just one. The repeat medians differed by less than 3% on both apps. TapLamp's first tap took 13.15 ms longer on R in the paired medians and R lost all four of those taps. The two series ran at different times, so subtracting B and M would give a poor estimate of the exact memory contribution. The control strongly suggests prioritizing the writable RAM change for broader validation. The additional compiler work has mixed incremental results. The paired test did not separate links from native instruction selection.

## Checks and limits

The main comparison covered 48 clean-home launches and 288 submissions. The memory control added 24 launches and 144 submissions. Each launch checked the bundle ID, process status, stdout, marker order, submission count, dimensions and SHA-256 of the final RGB frame against the [case definitions](../iNT/tools/experiments/region/phase_cases.json). Each release app logged one failure saving restorable state. FileManager also reported a missing SFUIRounded-Semibold font and LastResort substitution. No unexpected stderr occurred in either timing series. Final pixels do not verify every intermediate frame or persistence.

The [differential suite](../iNT/tools/experiments/region/check-fields.inc) adds 200 cases to the previous 224. It exercises four CAS orderings, mismatches, flags, sign exits, null pointers, unaligned field reads, protected or absent memory, poll budgets and resumption. Additional checks cover write observers, executable pages, rearming, protection changes, unmapping, editing only a look-ahead load, three indirect targets and relinking after modifying the second. All passed. A second full run using a private disk cache loaded 387 bodies with zero new generations. The cache tests included 12 concurrent publication rounds. All 19 engine fixtures and eight Python tests passed.

We also built a separate host with the current working tree and ran one profiled smoke test per workload against its current UIKit bridge. All matched the expected final RGB frames. Across the SwiftUI, SwiftUICore and AttributeGraph images, 110 of 120 first-action samples in Calculator and 135 of 135 in FileManager came before composition. The repeat figures were 56 of 57 and 56 of 56. Neither TapLamp action sampled those three images. These are guest-PC samples at irregular polling opportunities. They do not measure CPU percentages. This check used a different runtime and is excluded from all timing medians.

## Environment and reproduction

Offline iNT Application Mode on Windows 11 Pro x64, Intel Core Ultra 5 225H, logical CPU 6, Zig 0.14.1 and iOS 27.3 24C69. Windows 10 was not tested. Timed hosts ran serially. Separate checks and builds ran on another logical CPU during part of the study. The launcher used fresh temporary libraries, network off, no pasteboard and no notifyd. No System Mode services participated.

The common host, launcher and UIKit bridge use the [P0 snapshot](ios-x1-phases.md#setup-checks-and-limits) based on `dce4468`, before the scheduling changes in `95fad4e`. Both Unicorn-based baselines have the P0 counters available. W uses the guest-clock probe with no host compilation timer. The B archive is from `1057301`. For R and M we linked the same P0 host sources against different archives. SHA-256 prefixes are U `03B55FFBB09E626D`, B `F9B9FAAC4A1AA55B`, R `3F4FB332407BA3BB`, W `7CA34A19A30A00B6`, W DLL `1F0DDF3CA9184188`, M `45AF8B2EBFCA08B2`, UIKit `86BB315F2EA954C7` and phase 3 DLL `1B6C1BB1E418619D`. The R archive begins `B16752C89D5D4B19`.

Use the [P0 build instructions and inputs](ios-x1-phases.md#reproduce) to prepare a common host and runtime, the two release archives and TapLamp. Keep each executable with its matching libraries. To reproduce on another snapshot, link U, B, R and M against that same host and build W from the matching sources. Running on another snapshot is a new series.

- For B build the X1 archive using the tools at `0d120bb` with `-LookupRegion -ForwardRegisters` and a separate `-Output`.
- For M start with that B tree in an isolated directory. Apply [writable.patch](../iNT/tools/experiments/region/writable.patch) after `lookup.patch` without the diagnostic increment containing `X1_WRITABLE`, which is absent in B. Use `git apply --cached --recount` in the same staged Unicorn patch sequence. Rebuild in a fresh output directory. Only the `qemu/accel/tcg/cputlb.c` translation unit changes. The measured control replaced that object in a private copy of B with the original compiler flags.
- For R use the current [region build](../iNT/tools/experiments/region/build.ps1). Its default output is separate from standard iNT. For the pre-promotion diagnostic variant omit the writable patch in an isolated build. The native diagnostic rows used `IUWP_REGION_STATS=1` and frame diagnostics outside the timing series.

In a fresh PowerShell 7 session at the repository root set `$unicorn`, `$previous`, `$region`, `$wideProbe`, `$memory`, `$launcher`, `$inputs` and `$sysroot` to the paths above. Use the same logical CPU throughout. Mask 64 selects logical processor 6 on this machine.

```powershell
$py = 'iNT/.venv/Scripts/python.exe'
$p = 'iNT/tools/experiments/region'
& $py -B "$p/test_phase_report.py"
$dir = Join-Path $env:LOCALAPPDATA ("iNT-X1-" + [guid]::NewGuid())
[Diagnostics.Process]::GetCurrentProcess().ProcessorAffinity = 64
$common = @('--launcher', $launcher, '--region', $region, '--inputs', $inputs,
            '--sysroot', $sysroot, '--markers-only')
& $py -B "$p/profile_runs.py" @common --unicorn $unicorn --baseline-region $previous --wsm $wideProbe --output "$dir/main"
& $py -B "$p/phase_report.py" "$dir/main" --markers-only --with-baseline --output "$dir/main.csv"
& $py -B "$p/profile_runs.py" @common --memory-only $memory --output "$dir/pair"
& $py -B "$p/phase_report.py" "$dir/pair" --markers-only --memory-pair --output "$dir/pair.csv"
```

Group by case and host, take each column's median separately and divide `elapsed_ns` by one million. Reductions are one minus the ratio of medians. Paired wins compare individual runs with the same case and round. Keep raw logs, system images and executable caches local.
