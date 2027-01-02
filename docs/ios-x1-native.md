# X1 on Windows x64 · P1–P4 results

The [P0 follow-up](ios-x1-phases.md) breaks down startup, first use and repeated input on the same guest runtime, including SwiftUI samples and a UIKit control.

**Keep the region host experimental and disk caching opt-in.** X1 reduced the median time for Calculator with disk reuse off. WSM led all four FileManager rounds. A separate cache test found that loading a protected record cost more than emitting this small body locally.

Each entry is the median elapsed time in seconds across four fresh launches. N and R share one binary. Negative percentages mean less elapsed time. Each percentage compares the displayed configurations using unrounded medians.

| IPA and action | U · Unicorn | N · X1 memory only | R · X1 primed disk | W · WSM fork | N vs U | R vs U | R vs N |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Calculator 1.1.1 (3) · 7 + 5 = 12 | 10.279 | **10.015** | 10.139 | 10.769 | −2.57% | −1.37% | +1.23% |
| FileManager 1.3.3 (27) · My Files → Settings | 15.579 | 15.826 | 15.517 | **14.151** | +1.59% | −0.39% | −1.95% |

All [32 timed launches](ios-x1-native.csv) matched the reference pixels. Every host logged one permission error saving guest application state per run. Each Settings run also reported a missing SFUIRounded-Semibold font and fallback to LastResort. Frame equality does not establish working persistence or identical rendering to a physical iPhone.

On Calculator, N finished ahead of U twice, R once. On FileManager, N beat U once, R three times. The differences against U are small relative to run-to-run variation. R beat W in all Calculator rounds and trailed it in every FileManager round, by 1.366 s at the median. The app results alone cannot isolate the cache or predict the next workload.

## How much did persistence cost?

In a [separate 18-process fixture](ios-x1-cache.csv), the median first execution took **120.70 µs** with memory only, **7,420.60 µs** with a new disk write and **2,988.95 µs** with a previously saved record. The fixture tries all six orders, uses an ordinary reference run in a second engine before the candidate, and times only the candidate's first `uc_emu_start` for one signed hit. Each process verifies whether it generated, saved or reused code. These times include the first block translations and execution, plus any storage and protection work. They are not pure compiler or file I/O measurements.

With just three unique shapes in the IPA runs, local generation is cheap. Disk reuse eliminated native body generation on the second launch, with no consistent end-to-end benefit. Leave it off for routine use. Re-evaluate batching records if the compiler grows to cover more expensive regions.

## Implementation

1. **P1 · Dispatch coverage.** [The decoder](../iNT/tools/experiments/region/lookup.inc) starts at the conditional branch after a post-indexed pair load and a register comparison. It checks the loaded registers, zero test, bound comparison and loop target on one ordinary instruction page. It can now exit directly to the empty-slot destination. On a matching hit it recognizes both unshifted modifier XORs and a register branch through the other loaded word. BR, BRAA and BRAB use the existing architectural decoder for the actual destination, authentication, top-byte handling and branch type. The normal lookup uses that destination every time. A different hit sequence can still use the miss path.
2. **P2 · Register allocation and NZCV.** [The region allocator and emitter](../iNT/tools/experiments/region/x1-x64.inc) use a fixed allocation for this graph. R8 and R9 retain the key and selector across the comparison, zero test, budget guard and hit modifier. The bound path reuses the pair for the cursor and lower bound when their predecessors die. R10 is scratch for the guard, modifier and wrap choice. R11 is needed only for flags. The frontend marks the four earlier flag definitions dead. The native path computes the live subtraction at the exit, including no-borrow C and signed overflow V. The bound comparison replaces the first comparison on the repeating path. A poll fallback sees the comparison appropriate to its guest PC.
3. **P3 · Direct x64 generation.** The emitter writes position-independent instructions and resolves internal relative branches in a bounded buffer. The [backend hook](../iNT/tools/experiments/region/lookup.patch) uses a Win64 helper boundary for register synchronization and places those bytes inline in the host JIT buffer. The region body makes no call and stores no host address. TCG still translates the initial faultable load, optional bucket calculation, authentication and edges out of the region. The experiment covers one family of dispatch graphs. It does not replace the rest of Unicorn.
4. **P4 · Persistent reuse.** The per-engine cache holds up to 16 bodies. The optional [Windows cache](../iNT/tools/experiments/region/x1-cache.c) persists compiled bytes using user-bound DPAPI records. The build signature includes the compiler inputs. The exact key covers decoded words, mode, diagnostics and CPU field offsets. A short filename tag is only a filter. A reader verifies the full build identity, key and size before accepting a record. New files are flushed and atomically renamed. Wrong keys, damage and unavailable directories lead to local generation. Use a trusted, private directory outside guest storage. Other code running as that Windows user is within the trust boundary.

**Recovery.** The original guest load owns all memory faults. Each fused path checks both budget halves and pending stops before charging the skipped blocks. On a potential authentication trap the translator reverses the XORs, returns the reserved charge and executes the hit arm at its original PC. The full instruction span participates in invalidation. Inner stop points, unsupported instrumentation and cross-page tails prevent the relevant fusion.

## Execution evidence

In [four untimed processes with diagnostics enabled](ios-x1-diagnostics.csv), Calculator first generated three native bodies, saved all three and reused them in memory at another 31 sites. It completed 361,691 hit dispatches, 216,969 bounded traversals and 33,312 empty exits. A new Calculator process loaded three records, generated zero and completed 356,183 hit dispatches. The two FileManager launches loaded all three from the same private directory. Each generated zero and reused 39 more sites in memory. They completed 1,325,051 and 1,325,367 dispatches and 659,096 and 658,700 bounded traversals. The counter totals vary across launches. These four diagnostic processes all produced the expected final frames.

[The CPU tests](../iNT/tools/experiments/region/check.c) passed 224 differential cases. They compare registers, flags, PC, budget, poll and resume snapshots and error results against the ordinary translation path. Coverage includes plain and signed branches, wrong signatures, empty slots, bounds and missing memory. Additional checks change just the tail or hit instructions, exercise an unmapped page and internal end addresses, and test six flag boundaries. Disabling authentication permission after signing caused the expected exception at the branch PC with exactly one refund. All 18 existing Unicorn fixtures also passed against the new archive.

[Cache checks](../iNT/tools/experiments/region/cache_check.py) use separate processes. They exercised disabled and unavailable storage, first write, warm reuse, separate instrumented code, another guest register assignment, a valid but wrong record, bit damage, truncation, excess length and concurrent publishers. The tests check native execution results as well as the cache decisions. The final stress run covered 32 rounds of four concurrent processes, each followed by a fresh reader. A separate test held the damaged destination open through all retries, verified that execution still succeeded and checked successful repair on release.

## Measurement and reproduction

The x64 hosts were frozen at `dce4468b10710d8a561a5831c42b27d7f08051c0`, including NEON forwarding and the conditional branch link. All use the same UIKit bridge preceding `95fad4e`. The earlier [X1 baseline](ios-x1-ipa.md) uses a different bridge and translator. Compare hosts within this study. SHA-256 prefixes for U, X1, W, its DLL and UIKit are `C896B2C4B6996EAB`, `348A693DD33A4F1C`, `7CA34A19A30A00B6`, `1F0DDF3CA9184188` and `86BB315F2EA954C7`. After timing, the cache length check switched from the buffer size to its equivalent signed limit to resolve a compiler warning. With the same version header, Zig produced byte-identical optimized objects. A later concurrency stress test exposed a failed replacement under contention. The final writer retries a transient sharing, locking or access error up to four times and discards only its own temporary file if publication remains impossible. The new source hash automatically selects a new disk cache namespace. The single-process IPA timings preceded this change. The isolated 18-process cache measurements use the final writer.

U is patched Unicorn 2.1.4 and W is the [WSM fork](ios-arm64-backend.md#six-way-comparison-with-the-wsm-fork) at `f731984` with JIT authentication and the isolated 37-bit table. N and R use the same X1 executable with the same memory cache. R additionally loads from a primed directory. N has no disk cache. Each workload ran in four orders `UNWR NRUW RWNU WURN`. Every configuration occupied each launch position once and each ordered pair of different configurations was adjacent once. The runner primes ordinary code outside the timer because instrumented bodies have a separate key.

Windows 11 Pro x64, Intel Core Ultra 5 225H, Zig 0.14.1, affinity mask 64, iOS 27.3 24C69. Each run used offline Application Mode, a fresh process and a fresh app library. The time covers launching the IPA runner, guest startup, taps, a 390 × 844 BMP and exit. Installation and RGB verification are outside the timer. File caches were left warm. Workstation activity included fixture checks on a separate logical processor. The sample is small and it cannot establish a general speedup or a frame rate.

Use the [same release IPAs, sysroot, WSM build, taps and RGB references](ios-x1-ipa.md#reproduce). For the historical run use the P1–P4 experiment and build files on the frozen base. After preparing iNT, from the repository root run

```powershell
pwsh -NoProfile -File iNT/tools/experiments/region/build.ps1
$py = 'iNT/.venv/Scripts/python.exe'
& $py -B iNT/tools/experiments/region/cache_check.py iNT/build/x1-region/check.exe --rounds 32
& $py -B iNT/tools/experiments/region/cache_check.py iNT/build/x1-region/check.exe --measure
```

Define `$bench`, `$calc` and `$files` as in the earlier reproduction commands. Run the following in a fresh PowerShell 7 process. Keep the generated files local.

```powershell
[Diagnostics.Process]::GetCurrentProcess().ProcessorAffinity = 64
$cache = Join-Path $env:LOCALAPPDATA ("iNT-X1-" + [guid]::NewGuid())
& $py @bench @calc --diagnostic --cache $cache
& $py @bench @calc --diagnostic --cache $cache
& $py @bench @files --diagnostic --cache $cache
& $py @bench @files --diagnostic --cache $cache
& $py @bench @calc --compare-cache --cache $cache > calculator.csv
& $py @bench @files --compare-cache --cache $cache > filemanager.csv
```

The [runner](../iNT/tools/experiments/region/benchmark.py) checks exit status, unexpected output and the reference RGB digest. The archive combines the two timed CSVs and omits empty diagnostic columns.
